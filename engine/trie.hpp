#ifndef TRIE_HPP
#define TRIE_HPP

#include <string>
#include <vector>
#include <map>

// Represents one node in the Trie.
class TrieNode {
public:
    // Stores child nodes for each character.
    std::map<char, TrieNode*> children;

    // True if a complete word ends at this node.
    bool isEnd;

    TrieNode() : isEnd(false) {}
};

class Trie {
private:
    TrieNode* root;  // Starting node of the Trie.

    // Collects words starting from the given node.
    // Used to find all words matching a prefix.
    void collect(TrieNode* node,
                 std::string& word,
                 std::vector<std::string>& results,
                 std::size_t limit) const;

    // Deletes all nodes to free dynamically allocated memory.
    void clear(TrieNode* node);

public:
    // Creates an empty Trie.
    Trie();

    // Frees all memory used by the Trie.
    ~Trie();

    // Inserts a word into the Trie character by character.
    void insert(const std::string& word);

    // Returns words that start with the given prefix.
    // The default maximum number of suggestions is 10.
    std::vector<std::string> autocomplete(
        const std::string& prefix,
        std::size_t limit = 10
    ) const;
};

#endif