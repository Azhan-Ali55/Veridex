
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
            std::tolower(static_cast<unsigned char>(result[i]))
        );

    return result;
}

} // namespace


Ranker::Ranker(const ForwardIndex& forward, BarrelManager& barrels, const DocStore& documents)
    : forward_(forward),
      barrels_(barrels),
      documents_(documents),
      averageLength_(0.0),
      meta_(NULL) {

    // Calculate average document length.
    for (std::size_t i = 0; i < forward_.size(); ++i)
        averageLength_ += forward_.docLength(
            static_cast<std::uint32_t>(i));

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
            std::uint32_t best =
                std::numeric_limits<std::uint32_t>::max();

            while (x < a.size() && y < b.size()) {
                std::uint32_t distance =
                    a[x] > b[y] ? a[x] - b[y] : b[y] - a[x];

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
double Ranker::metadataBonus(
    const DocRecord& doc, const std::string& agency) const {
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

// Main ranking function.
bool Ranker::rank(
    const std::vector<std::uint32_t>& queryWordIDs,
    std::vector<SearchResult>& results,
    std::string& error,
    const std::string& agency) {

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

    // Remove duplicate and invalid word IDs.
    std::vector<std::uint32_t> query;
    std::set<std::uint32_t> seen;

    for (std::size_t i = 0; i < queryWordIDs.size(); ++i) {
        if (queryWordIDs[i] < barrels_.totalWords() &&
            seen.insert(queryWordIDs[i]).second)
            query.push_back(queryWordIDs[i]);
    }

    if (query.empty()) return true;

    // Keep the required barrels available during this query.
    BarrelQueryGuard guard(barrels_, error);

    if (!guard.active()) {
        if (error.empty()) error = "Could not start barrel query.";
        return false;
    }

    std::map<std::uint32_t, Candidate> candidates;
    std::vector<PostingsView> views;

    for (std::size_t t = 0; t < query.size(); ++t) {
        error.clear();
        PostingsView view = barrels_.getPostings(query[t], error);

        if (!error.empty()) return false;

        double N = barrels_.documentCount();
        double df = view.documentFrequency();

        double idf = std::log(1.0 + (N - df + 0.5) / (df + 0.5));

        for (std::size_t p = 0; p < view.size(); ++p) {
            const BarrelPosting& posting = view[p];
            if (posting.docID >= forward_.size())
                continue;

            // Give title and abstract matches higher importance.
            double tf = 3.0 * posting.titleTF + 2.0 * posting.abstractTF + view.bodyTF(p);
            double length = forward_.docLength(posting.docID);

            // BM25 score.
            double k1 = 1.2, b = 0.75;
            double denominator = tf + k1 * (1.0 - b + b * length / averageLength_);
            double score = idf * tf * (k1 + 1.0) / denominator;

            // Create candidate if this is its first matching word.
            std::map<std::uint32_t, Candidate>::iterator it = candidates.find(posting.docID);
            if (it == candidates.end()) {
                it = candidates.insert(
                    std::make_pair(posting.docID, Candidate(query.size()))
                ).first;
            }

            Candidate& candidate = it->second;
            candidate.score += score;

            // Save positions for proximity scoring.
            for (std::uint32_t x = 0; x < posting.tf; ++x)
                candidate.positions[t].push_back(view.position(p, x));
        }

        // Keep postings alive until scoring is complete.
        views.push_back(std::move(view));
    }

    // Add proximity and metadata bonuses.
    for (std::map<std::uint32_t, Candidate>::iterator it =
             candidates.begin(); it != candidates.end(); ++it) {

                it->second.score += proximityBonus(it->second.positions);

        if (meta_ != NULL && it->first < meta_->size()) {
            // Fast path: no disk access.
            const DocMeta& m = meta_->get(it->first);
            it->second.score +=
                metadataBonusFields(m.date, m.type, m.agencies, agency);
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
