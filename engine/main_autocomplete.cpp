
#include "trie.hpp"

#include <iostream>
#include <fstream>
#include <string>
#include <cctype>

int main(int argc, char* argv[]) {
    if (argc != 2) {
        std::cout << "{\"error\":\"Provide a prefix\"}\n";
        return 1;
    }

    std::string prefix = argv[1];

    // Convert prefix to lowercase.
    for (std::size_t i = 0; i < prefix.length(); i++) {
        prefix[i] = static_cast<char>(
            std::tolower(static_cast<unsigned char>(prefix[i]))
        );

        if (!std::isalnum(static_cast<unsigned char>(prefix[i]))) {
            std::cout << "{\"suggestions\":[]}\n";
            return 0;
        }
    }

    // Load the existing vocabulary.
    std::ifstream file("lexicon.txt");

    if (!file.is_open()) {
        std::cout << "{\"error\":\"Cannot open lexicon.txt\"}\n";
        return 1;
    }

    Trie trie;
    std::string line;

    while (std::getline(file, line)) {
        std::size_t tab = line.find('\t');

        if (tab == std::string::npos)
            continue;

        std::string word = line.substr(tab + 1);

        if (!word.empty())
            trie.insert(word);
    }

    file.close();

    // Get the top 10 suggestions.
    std::vector<std::string> results =
        trie.autocomplete(prefix, 10);

    // Return suggestions as JSON.
    std::cout << "{\"suggestions\":[";

    for (std::size_t i = 0; i < results.size(); i++) {
        if (i > 0)
            std::cout << ",";

        std::cout << "\"" << results[i] << "\"";
    }
    std::cout << "]}\n";

    return 0;
}
