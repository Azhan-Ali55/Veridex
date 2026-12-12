#include "trie.hpp"

// Creates the root node of an empty Trie.
Trie::Trie() {
    root = new TrieNode();
}

// Frees all dynamically allocated Trie nodes.
Trie::~Trie() {
    clear(root);
}

// Recursively deletes a node and all its child nodes.
void Trie::clear(TrieNode* node) {
    if (node == NULL)
        return;

    // First delete all child nodes.
    for (std::map<char, TrieNode*>::iterator it = node->children.begin(); it != node->children.end(); ++it) {
        clear(it->second);
    }

    // Delete the current node after its children.
    delete node;
}

// Inserts a word into the Trie, one character at a time.
void Trie::insert(const std::string& word) {
    TrieNode* current = root;

    for (std::size_t i = 0; i < word.length(); i++) {
        char ch = word[i];
        // Create a new node if the character does not exist.
        if (current->children.find(ch) == current->children.end()) {
            current->children[ch] = new TrieNode();
        }

        // Move to the next character's node.
        current = current->children[ch];
    }

    // Mark the last node as the end of a complete word.
    current->isEnd = true;
}

// Collects complete words starting from the given node.
void Trie::collect(
    TrieNode* node,
    std::string& word,
    std::vector<std::string>& results,
    std::size_t limit
) const {
    // Stop when the required number of suggestions is reached.
    if (results.size() >= limit)
        return;

    // If this node marks the end of a word, save it.
    if (node->isEnd)
        results.push_back(word);

    // Visit all child nodes to explore possible words.
    for (std::map<char, TrieNode*>::const_iterator it =
         node->children.begin();
         it != node->children.end(); ++it) {

        if (results.size() >= limit)
            break;

        // Add the current character to the word.
        word.push_back(it->first);

        // Recursively explore the child node.
        collect(it->second, word, results, limit);

        // Remove the last character before exploring another path.
        word.pop_back();
    }
}

// Finds words that start with the given prefix.
std::vector<std::string> Trie::autocomplete(const std::string& prefix, std::size_t limit) const {
    std::vector<std::string> results;
    TrieNode* current = root;

    // Traverse the Trie to find the prefix.
    for (std::size_t i = 0; i < prefix.length(); i++) {
        char ch = prefix[i];

        // Return an empty result if the prefix does not exist.
        if (current->children.find(ch) == current->children.end()) {
            return results;
        }

        // Move to the next character.
        current = current->children[ch];
    }

    // Start collecting suggestions from the prefix node.
    std::string word = prefix;
    collect(current, word, results, limit);
    return results;
}