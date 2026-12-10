
#ifndef LEXICON_HPP
#define LEXICON_HPP

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

// Shared vocabulary and text-processing rules for indexing and searching.
class Lexicon {
public:
    Lexicon() = default;

    // Convert text into lowercase [a-z0-9] tokens of length 2-30.
    static std::vector<std::string> tokenize(const std::string& text);

    // Remove Federal Register headers and page markers from document text.
    static std::string cleanBody(const std::string& text);

    // Insert a new word or return its existing ID.
    int addWord(const std::string& word);

    // Return the wordID, or -1 if the word does not exist.
    int getId(const std::string& word) const;

    // Return the word associated with an ID.
    const std::string& getWord(int id) const;

    // Return the number of unique words.
    std::size_t size() const;

    // Build vocabulary from title, abstract and cleaned document text.
    bool build(const std::string& docsPath);

    // Save vocabulary as wordID<TAB>word.
    bool save(const std::string& path) const;

    // Load and validate a previously saved vocabulary.
    bool load(const std::string& path);

private:
    std::unordered_map<std::string, int> ids_; // Word to wordID.
    std::vector<std::string> words_;           // wordID to word.

    // Tokenize text and add its words to the vocabulary.
    void addText(const std::string& text);
};

#endif
