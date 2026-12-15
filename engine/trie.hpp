#ifndef TRIE_HPP
#define TRIE_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Prefix tree for autocomplete.
//
// Nodes live in flat arrays (no per-node heap allocation, no std::map), so a
// 360,000-word vocabulary costs about 25 MB. Each node has a first-child and a
// next-sibling link (children kept sorted by character).
//
// Suggestions are ranked by weight (the engine uses document frequency), not
// alphabetically. To keep every keystroke cheap:
//   * nodes up to kCachedDepth characters deep keep their best kTop words,
//     so short prefixes (the ones with huge subtrees) are answered in O(depth);
//   * deeper prefixes have small subtrees, which are searched directly with a
//     bounded node budget.
// Nothing here scans the lexicon, ranks documents or touches the index.
//
// Not thread-safe: callers serialise insert() against autocomplete().
class Trie {
public:
    Trie();

    // Adds a word (lowercase letters and digits) or raises the weight of an
    // existing one. A word with weight 0 is never suggested.
    void insert(const std::string& word, std::uint32_t weight = 1);

    // Up to `limit` words that start with `prefix`, highest weight first
    // (ties: alphabetical). `prefix` itself is included when it is a word.
    std::vector<std::string> autocomplete(const std::string& prefix, std::size_t limit = 5) const;

    std::size_t wordCount() const { return words_; }
    std::size_t nodeCount() const { return ch_.size(); }

    static const std::size_t kCachedDepth = 3;
    static const std::size_t kTop = 8;

private:
    struct Best { std::uint32_t weight; std::uint32_t node; };

    std::uint32_t child(std::uint32_t node, unsigned char c) const;
    std::uint32_t addChild(std::uint32_t node, unsigned char c);
    std::string wordOf(std::uint32_t node) const;
    void offer(std::vector<Best>& best, std::uint32_t weight, std::uint32_t node, std::size_t cap) const;
    void search(std::uint32_t node, std::vector<Best>& best, std::size_t cap, std::size_t& budget) const;
    bool better(const Best& a, const Best& b) const;

    std::vector<std::uint32_t> firstChild_, nextSibling_, parent_, weight_;
    std::vector<unsigned char> ch_;
    std::vector<std::vector<Best> > top_;   // only for nodes with depth <= kCachedDepth
    std::vector<unsigned char> depth_;
    std::size_t words_;
};

#endif
