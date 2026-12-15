#include "trie.hpp"

#include <algorithm>

namespace {
const std::uint32_t kNone = 0xFFFFFFFFu;
const std::size_t kNodeBudget = 60000;  // upper bound on nodes visited per lookup
}

Trie::Trie() : words_(0) {
    firstChild_.push_back(kNone);
    nextSibling_.push_back(kNone);
    parent_.push_back(kNone);
    weight_.push_back(0);
    ch_.push_back(0);
    depth_.push_back(0);
    top_.push_back(std::vector<Best>());
}

std::uint32_t Trie::child(std::uint32_t node, unsigned char c) const {
    for (std::uint32_t k = firstChild_[node]; k != kNone; k = nextSibling_[k]) {
        if (ch_[k] == c) return k;
        if (ch_[k] > c) break;  // siblings are sorted
    }
    return kNone;
}

std::uint32_t Trie::addChild(std::uint32_t node, unsigned char c) {
    const std::uint32_t id = static_cast<std::uint32_t>(ch_.size());
    firstChild_.push_back(kNone);
    nextSibling_.push_back(kNone);
    parent_.push_back(node);
    weight_.push_back(0);
    ch_.push_back(c);
    depth_.push_back(static_cast<unsigned char>(depth_[node] < 255 ? depth_[node] + 1 : 255));
    top_.push_back(std::vector<Best>());

    // Insert keeping siblings sorted by character.
    std::uint32_t prev = kNone, k = firstChild_[node];
    while (k != kNone && ch_[k] < c) { prev = k; k = nextSibling_[k]; }
    nextSibling_[id] = k;
    if (prev == kNone) firstChild_[node] = id;
    else nextSibling_[prev] = id;
    return id;
}

bool Trie::better(const Best& a, const Best& b) const {
    if (a.weight != b.weight) return a.weight > b.weight;
    return wordOf(a.node) < wordOf(b.node);
}

void Trie::offer(std::vector<Best>& best, std::uint32_t weight, std::uint32_t node, std::size_t cap) const {
    for (std::size_t i = 0; i < best.size(); ++i)
        if (best[i].node == node) { best.erase(best.begin() + i); break; }
    Best b = { weight, node };
    std::size_t pos = 0;
    while (pos < best.size() && !better(b, best[pos])) ++pos;
    if (pos >= cap) return;
    best.insert(best.begin() + pos, b);
    if (best.size() > cap) best.pop_back();
}

void Trie::insert(const std::string& word, std::uint32_t weight) {
    if (word.empty()) return;
    std::uint32_t node = 0;
    std::vector<std::uint32_t> cached;  // ancestors (and the word node) that keep a top list
    for (std::size_t i = 0; i < word.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(word[i]);
        std::uint32_t next = child(node, c);
        if (next == kNone) next = addChild(node, c);
        node = next;
        if (i + 1 <= kCachedDepth) cached.push_back(node);
    }
    if (weight_[node] == 0 && weight > 0) ++words_;
    weight_[node] += weight;
    if (weight_[node] == 0) return;
    for (std::size_t i = 0; i < cached.size(); ++i)
        offer(top_[cached[i]], weight_[node], node, kTop);
}

std::string Trie::wordOf(std::uint32_t node) const {
    std::string w;
    for (; node != 0 && node != kNone; node = parent_[node]) w.push_back(static_cast<char>(ch_[node]));
    std::reverse(w.begin(), w.end());
    return w;
}

void Trie::search(std::uint32_t node, std::vector<Best>& best, std::size_t cap, std::size_t& budget) const {
    if (budget == 0) return;
    --budget;
    if (weight_[node] > 0) offer(best, weight_[node], node, cap);
    for (std::uint32_t k = firstChild_[node]; k != kNone; k = nextSibling_[k]) {
        search(k, best, cap, budget);
        if (budget == 0) return;
    }
}

std::vector<std::string> Trie::autocomplete(const std::string& prefix, std::size_t limit) const {
    std::vector<std::string> out;
    if (prefix.empty() || limit == 0) return out;
    std::uint32_t node = 0;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        node = child(node, static_cast<unsigned char>(prefix[i]));
        if (node == kNone) return out;
    }
    if (prefix.size() <= kCachedDepth && limit <= kTop) {
        const std::vector<Best>& cached = top_[node];
        for (std::size_t i = 0; i < cached.size() && i < limit; ++i) out.push_back(wordOf(cached[i].node));
        return out;
    }
    std::vector<Best> best;
    std::size_t budget = kNodeBudget;
    search(node, best, limit, budget);
    for (std::size_t i = 0; i < best.size(); ++i) out.push_back(wordOf(best[i].node));
    return out;
}
