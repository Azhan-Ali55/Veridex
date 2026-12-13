#include <iostream>
#include "doc_store.hpp"

using namespace std;

int main(int argc, char* argv[]) {

    if (argc != 4) {
        cerr << "Usage: " << argv[0]
             << " <docs.jsonl> <doc_store_data.jsonl> <doc_store_offsets.idx>\n";
        return 1;
    }

    DocStore store;

    if (!store.build(argv[1], argv[2], argv[3])) {
        cerr << "Document store build failed: " << store.error() << '\n';
        return 1;
    }

    cout << "Documents stored: " << store.stats().documents << '\n';
    cout << "Bad lines skipped: " << store.stats().badLines << '\n';
    return 0;
}