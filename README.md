
# Veridex

A search engine built with C++ and Python, indexing the U.S. Federal Register.

## Components

| Component | Source | What it does | Output |
|---|---|---|---|
| Downloader | `scripts/download_fr.py` | Fetches Federal Register documents | `data/docs.jsonl` |
| Lexicon builder | `engine/lexicon.cpp` | Maps each word to a wordID | `lexicon.txt` |
| Forward index builder | `engine/forward_index.cpp` | Maps each docID to a document record | `forward_index.bin` |
| Inverted index builder | `engine/inverted_index.cpp` | Maps each wordID to documents containing that word, with frequencies and positions | `inverted_index.bin` |

## Quick start

All commands run from the repo root. The examples use the included 500-document sample (`sample/sample_500.jsonl`).

### Lexicon

```bash
g++ -std=c++11 -O2 engine/main_lexicon.cpp engine/lexicon.cpp -o engine/lexicon.exe
./engine/lexicon.exe sample/sample_500.jsonl lexicon.txt
```

Output: `lexicon.txt`, one `wordID<TAB>word` per line. Tokenizer rules are in [DESIGN.md](DESIGN.md).

**Full dataset (48,341 documents):** 361,353 unique words, 40 s, 124 MB peak RAM.

### Forward index

```bash
g++ -std=c++11 -O2 engine/main_forward.cpp engine/forward_index.cpp engine/lexicon.cpp -o engine/forward_index.exe
./engine/forward_index.exe sample/sample_500.jsonl lexicon.txt forward_index.bin
```

Output: `forward_index.bin`, one record per document in docID order.

### Inverted index

```bash
g++ -std=c++11 -O2 engine/main_inverted.cpp engine/inverted_index.cpp engine/forward_index.cpp engine/lexicon.cpp -o engine/inverted_index.exe
./engine/inverted_index.exe forward_index.bin lexicon.txt sample/sample_500.jsonl inverted_index.bin
```

Output: `inverted_index.bin`, one posting list per wordID. The lexicon and forward index must be generated from the same dataset before building the inverted index.

## Forward index

Maps each document to the words it contains and how often (docID -> `(wordID, tf)`). It is the input for building the inverted index. It stores no titles, dates or agencies; those go in a separate document store.

**Contents per document:** a list of `(wordID, tf)` pairs sorted by wordID, and the document length in tokens (sum of its `tf` values). It indexes the same fields as the lexicon: title, abstract and cleaned text.

**docID rule:** docIDs are assigned to valid JSON lines in file order (0, 1, 2, ...). Blank and malformed lines are skipped and do not consume a docID. The inverted indexer and the document store must follow the same rule.

**File format (`forward_index.bin`):**
- Versioned, little-endian binary with magic `FWDIDX03`
- Header, then a per-document table, then fixed-size `(wordID, tf)` entries
- Saved via a temp file and rename
- `load()` rejects wrong-magic, truncated, over-long or inconsistent files, and leaves the existing index untouched

**Size:** about 22 million entries and a 177 MB file for the full 48k-document dataset (estimated from the sample repeated to full size).

**Build** (from the repo root; the lexicon must be built first from the same corpus file):

```
g++ -std=c++11 -O2 engine/main_forward.cpp engine/forward_index.cpp engine/lexicon.cpp -o engine/forward_index.exe
./engine/forward_index.exe sample/sample_500.jsonl lexicon.txt forward_index.bin
```

See `DESIGN.md` for the exact file layout.

## Inverted index

Maps each word to the documents containing it (wordID -> posting list). It is built directly from the forward index and uses the original documents to recover word positions and field-specific frequencies.

**Contents per word:** a list of postings sorted by docID, along with a shared vector of word positions. Each posting contains:

- `docID`: ID of the document containing the word
- `tf`: total number of occurrences of the word in the document
- `positionOffset`: starting offset of the posting's positions
- `titleTF`: number of occurrences in the title
- `abstractTF`: number of occurrences in the abstract

Body frequency is calculated using `bodyTF()` as `tf - titleTF - abstractTF`. Document frequency is the number of postings belonging to a word.

**Construction:** the forward index is traversed in docID order to generate posting lists. Memory is allocated beforehand based on the number of postings and positions required for each word. The original documents are then tokenized using the existing lexicon functions to recover positions and verify term frequencies against the forward index.

**docID rule:** follows the same rule as the forward index. Blank and malformed JSON lines are skipped and do not consume a docID.

**Word positions:** zero-based token positions across the title, abstract and cleaned text, processed in that order. Positions and field frequencies support frequency-based ranking, position-based ranking and future phrase searching.

**Data structures:**
- Vector of posting lists indexed directly by wordID
- Vector of postings sorted by docID
- Shared positions vector for each word to reduce memory allocation overhead

**File format (`inverted_index.bin`):**
- Versioned, little-endian binary with magic `INVIDX02`
- Header containing document count and vocabulary size
- Each posting list contains document frequency, position count, posting records and word positions
- Position offsets are reconstructed during loading
- Saved via a temp file before replacing the destination file
- `load()` rejects wrong-magic, truncated, over-long or inconsistent files, and leaves the existing index untouched

**Complexity:** let V be the vocabulary size, D the number of documents, P the number of forward index entries and T the total number of indexed tokens.

- Posting list construction and position allocation: O(V + D + P + T)
- Position recovery after tokenization: O(T + D + P) expected
- Posting list lookup: O(1)
- Memory usage: O(V + P + T)
- Posting list traversal: O(DF), where DF is the document frequency

**Sample dataset (500 documents):**

| Metric | Result |
|---|---:|
| Documents indexed | 500 |
| Unique words | 30,648 |
| Posting lists | 30,648 |
| Total postings | 230,561 |
| Word positions | 1,529,717 |
| Invalid JSON lines | 0 |
| Index size | 10,053,044 bytes (9.59 MiB) |

**Build** (from the repo root; the lexicon and forward index must be built first from the same corpus file):

```
g++ -std=c++11 -O2 engine/main_inverted.cpp engine/inverted_index.cpp engine/forward_index.cpp engine/lexicon.cpp -o engine/inverted_index.exe
./engine/inverted_index.exe forward_index.bin lexicon.txt sample/sample_500.jsonl inverted_index.bin
```

**Build using Visual Studio (MSVC):**

```powershell
cl /EHsc /O2 /std:c++14 engine\main_inverted.cpp engine\inverted_index.cpp engine\forward_index.cpp engine\lexicon.cpp /Fe:engine\inverted_index.exe
.\engine\inverted_index.exe forward_index.bin lexicon.txt sample\sample_500.jsonl inverted_index.bin
```

**Testing:**

The inverted index is tested against the forward index and original documents to verify term frequencies, word positions, field frequencies and binary loading. Corrupted files are also tested to ensure invalid indexes are rejected.

```bash
g++ -std=c++11 -O2 -Iengine tests/test_inverted_index.cpp engine/inverted_index.cpp engine/forward_index.cpp engine/lexicon.cpp -o engine/test_inverted.exe
./engine/test_inverted.exe forward_index.bin lexicon.txt sample/sample_500.jsonl inverted_index.bin
```

Using Visual Studio (MSVC):

```powershell
cl /EHsc /O2 /std:c++14 /Iengine tests/test_inverted_index.cpp engine/inverted_index.cpp engine/forward_index.cpp engine/lexicon.cpp /Fe:engine/test_inverted.exe
.\engine\test_inverted.exe forward_index.bin lexicon.txt sample\sample_500.jsonl inverted_index.bin
```

**Test results:**

```
Term frequency test passed.
Word position test passed.
Field frequency test passed.
Corrupted file test passed.

All tests passed successfully!
Documents: 500
Unique words: 30648
Verified postings: 230561
Verified positions: 1529717
```

The inverted index has been compiled and tested using GCC and Microsoft Visual C++ against the included 500-document sample. Full-dataset performance and memory usage are yet to be benchmarked.

## Data

Source: [FederalRegister.gov API](https://www.federalregister.gov/developers/documentation/api/v1) (Office of the Federal Register, NARA), public domain.

Downloader: `scripts/download_fr.py`

## Barrel Manager

The Barrel Manager provides efficient access to the inverted index by loading only the barrels required to process a search query. Instead of loading the complete inverted index into RAM, it uses the barrel manifest to identify and retrieve the relevant posting lists.

The manager works directly with the existing Barrel Builder and Barrel Storage implementations. No modifications were made to the original Lexicon, Forward Index or Inverted Index.

**Source files:**

| File | Purpose |
|---|---|
| `engine/barrel_manager.hpp` | Barrel Manager interface, posting views and cache structures |
| `engine/barrel_manager.cpp` | Manifest routing, selective loading, LRU caching and memory management |
| `engine/main_search.cpp` | Interactive single-word and multi-word search |
| `tests/test_barrel_manager.cpp` | Automated correctness, caching and equivalence tests |

**Features:**

- Manifest-only barrel initialization at startup
- Binary search over wordID ranges
- On-demand barrel loading
- Byte-based Least Recently Used (LRU) cache
- Zero-copy posting views
- Query pinning to prevent premature barrel eviction
- Cache hit, cache miss and eviction counters
- Disk-read and decoded-cache memory measurements
- Single-word searching
- Multi-word AND searching
- Basic frequency and position-based ranking
- Query execution time and peak process memory measurements
- Error handling for invalid, missing and corrupted barrels

### Barrel identification

The manifest contains the wordID range and metadata of each barrel. When a wordID is requested, the manager performs a binary search over the sorted manifest ranges to identify the corresponding barrel.

Only the required barrel is loaded through the existing storage interface.

Once the barrel has been loaded, the local word index is calculated as:

```
localWord = wordID - firstWordID
```

The `wordStart` directory determines the start and end of the corresponding posting list.

### LRU cache

The manager uses a Least Recently Used cache with a configurable memory limit measured in bytes.

When a barrel is requested:

- If the barrel is already cached, the manager retrieves it without reading the barrel file again.
- If the barrel is not cached, the manager loads it using the storage layer.
- Recently accessed barrels are moved to the front of the LRU list.
- When additional cache space is required, the least recently used unpinned barrels are evicted.
- Barrels currently required by a query remain pinned.
- Requests that cannot fit within the configured cache budget are rejected with an appropriate error.

This reduces repeated disk operations and improves query performance.

### Zero-copy posting views

Posting lists are accessed through lightweight views rather than copied into new vectors.

Each view maintains shared ownership of the loaded barrel and identifies the range of postings belonging to the requested word.

The original document IDs, term frequencies, title frequencies, abstract frequencies and resolved word positions remain accessible through these views.

Position offsets are interpreted according to the existing barrel-level positions array.

### Data structures

| Data structure | Purpose |
|---|---|
| Vector | Manifest entries, posting records and positions |
| Hash map (`unordered_map`) | Efficient cached-barrel lookup |
| Doubly linked list (`list`) | Maintaining LRU access order |
| Shared pointer (`shared_ptr`) | Safe barrel ownership and posting-view lifetime |
| Binary search | Identifying the required barrel |

### Complexity

Let B be the number of barrels, C the number of cached barrels, and n and m the sizes of two posting lists.

- Barrel identification: O(log B)
- Cache lookup: O(1) average
- LRU order update: O(1)
- Posting access: O(1)
- Position access: O(1)
- Cache eviction: O(C) worst case when skipping pinned entries
- Intersection of two sorted posting lists: O(n + m)
- Manifest memory usage: O(B)
- Cached barrel memory: bounded by the configured decoded-cache budget

Disk loading time depends on the size of the requested barrel.

### Query processing

The search program uses the existing lexicon to tokenize queries and convert query words into wordIDs.

For each wordID, the Barrel Manager retrieves the corresponding posting list. Multi-word queries use intersection of sorted posting lists to identify documents containing all query words.

The matching documents are ranked using basic term frequency, field frequency and word-position information.

The search program does not load the complete inverted index.

### Build using GCC

Run the following commands from the repository root.

Compile the Barrel Manager tests:

```bash
g++ -std=c++11 -O2 -Iengine tests/test_barrel_manager.cpp engine/barrel_manager.cpp engine/barrel_storage.cpp engine/inverted_index.cpp engine/forward_index.cpp engine/lexicon.cpp -o engine/test_barrel_manager.exe
```

Compile the search demonstration using MinGW on Windows:

```bash
g++ -std=c++11 -O2 -Iengine engine/main_search.cpp engine/barrel_manager.cpp engine/barrel_storage.cpp engine/lexicon.cpp -o engine/search.exe -lpsapi
```

On Linux, omit `-lpsapi`.

### Build using Visual Studio (MSVC)

Compile the Barrel Manager tests:

```powershell
cl /EHsc /O2 /std:c++14 /Iengine tests\test_barrel_manager.cpp engine\barrel_manager.cpp engine\barrel_storage.cpp engine\inverted_index.cpp engine\forward_index.cpp engine\lexicon.cpp /Fe:engine\test_barrel_manager.exe
```

Compile the search demonstration:

```powershell
cl /EHsc /O2 /std:c++14 /Iengine engine\main_search.cpp engine\barrel_manager.cpp engine\barrel_storage.cpp engine\lexicon.cpp /Fe:engine\search.exe
```

### Generate sample barrels

The lexicon, forward index and inverted index must already be generated from the same dataset.

Compile the existing Barrel Builder using Visual Studio:

```powershell
cl /EHsc /O2 /std:c++14 /Iengine engine\main_barrels.cpp engine\barrel_builder.cpp engine\barrel_storage.cpp engine\inverted_index.cpp engine\forward_index.cpp engine\lexicon.cpp /Fe:engine\build_barrels.exe /link Psapi.lib
```

Generate barrels with a target size of 0.5 MiB:

```powershell
.\engine\build_barrels.exe inverted_index.bin barrels_small 0.5
```

A smaller barrel size is used for the 500-document sample to ensure that the inverted index is divided into multiple barrels for selective-loading tests.

### Run the search demonstration

```powershell
.\engine\search.exe lexicon.txt barrels_small 4
```

The last argument specifies a decoded-cache budget of 4 MiB.

Example queries:

```
federal
federal regulation
federal government environmental protection agency
```

Repeating a query demonstrates cache reuse and avoids unnecessary barrel-file reads.

Use `:quit` to exit the search program.

### Synthetic testing

Run:

```powershell
.\engine\test_barrel_manager.exe sample\sample_barrels
```

Test output:

```
PASS: 65 checks (startup, routing, zero-copy view, cache, LRU, pinning, limits)
```

The synthetic tests verify:

- Manifest-only initialization
- WordID routing and barrel boundaries
- Selective barrel loading
- Multiple words belonging to the same barrel
- Multiple words belonging to different barrels
- Repeated barrel access and cache reuse
- Empty posting lists
- Invalid wordIDs
- LRU eviction
- Query pinning
- Posting-view lifetime
- Cache memory limits
- Oversized barrel handling
- Position retrieval
- Missing and corrupted barrel handling

### Real-index equivalence testing

The Barrel Manager was tested against the original inverted index generated from the included 500-document Federal Register sample.

Run:

```powershell
.\engine\test_barrel_manager.exe barrels_small inverted_index.bin
```

Actual test output:

```
Real equivalence: 30648 words, 230561 postings, 1529717 positions, 22 barrel loads
PASS: 2082789 checks
```

**Test results:**

| Metric | Result |
|---|---:|
| Documents indexed | 500 |
| Unique words verified | 30,648 |
| Barrels verified | 22 |
| Postings verified | 230,561 |
| Positions verified | 1,529,717 |
| Synthetic checks passed | 65 |
| Real-index equivalence checks passed | 2,082,789 |
| Failed checks | 0 |

The equivalence tests confirm that the document IDs, term frequencies, field frequencies and resolved word positions retrieved through the Barrel Manager match the original inverted index.

### Selective-loading demonstration

Two-word query:

```
federal regulation
```

Actual output:

```
Matches: 89
docID=398 score=223.006
docID=496 score=188.011
docID=167 score=176.278
docID=495 score=90.006
docID=9 score=89.007
docID=5 score=77.143
docID=70 score=77.001
docID=396 score=76.073
docID=4 score=75.006
docID=229 score=64.068

Barrels loaded: 1
Hits: 1
Misses: 1
File bytes: 518640
Evictions: 0
Decoded cache bytes: 1025432
Peak process bytes: 8695808
Query ms: 3.470
```

One of the required barrels was already cached, while the other barrel was loaded from disk.

Repeating the same query:

```
Matches: 89
Barrels loaded: 0
Hits: 2
Misses: 0
File bytes: 0
Evictions: 0
Decoded cache bytes: 1025432
Peak process bytes: 8695808
Query ms: 0.074
```

Both required barrels were retrieved from the cache. The search results and ranking scores remained unchanged.

Five-word query:

```
federal government environmental protection agency
```

Actual output:

```
Matches: 21
Barrels loaded: 3
Hits: 2
Misses: 3
File bytes: 1549448
Evictions: 0
Decoded cache bytes: 2574928
Peak process bytes: 9945088
Query ms: 7.719
```

### Performance benchmarks

The following measurements were obtained on Windows using Microsoft Visual C++ and the included 500-document sample dataset.

| Metric | Two-word query | Repeated two-word query | Five-word query |
|---|---:|---:|---:|
| Matching documents | 89 | 89 | 21 |
| Query execution time | 3.470 ms | 0.074 ms | 7.719 ms |
| Barrels loaded | 1 | 0 | 3 |
| Cache hits | 1 | 2 | 2 |
| Cache misses | 1 | 0 | 3 |
| File bytes loaded | 518,640 | 0 | 1,549,448 |
| Cache evictions | 0 | 0 | 0 |
| Decoded cache bytes | 1,025,432 | 1,025,432 | 2,574,928 |
| Peak process memory | 8.29 MiB | 8.29 MiB | 9.48 MiB |

The repeated two-word query demonstrated:

- Approximately 46.9x faster execution in these measurements
- Approximately 97.87% reduction in query execution time
- 100% cache hit rate
- Zero additional barrel-file reads
- Identical matching documents and ranking scores

### Performance requirements

| Requirement | Project target | Sample result |
|---|---:|---:|
| Five-word query | Under 1500 ms | 7.719 ms |
| RAM usage for datasets under 100,000 documents | Maximum 2 GB | 9.48 MiB peak observed |
| Selective barrel loading | Required | Verified |
| Multi-word AND searching | Required | Verified |
| Posting equivalence | Required for correctness | Verified |

These measurements demonstrate the functionality and efficiency of the Barrel Manager on the sample dataset. Full-dataset benchmarking is required to establish compliance at the intended dataset scale.

### Compatibility

The Barrel Manager uses the existing `BarrelData`, `BarrelPosting`, manifest and storage interfaces.

It does not introduce a second inverted index or modify the existing indexing components.

All original posting information is preserved, including:

- Document IDs
- Total term frequencies
- Title term frequencies
- Abstract term frequencies
- Resolved word positions

The implementation has been compiled and tested using GCC and Microsoft Visual C++.

### Limitations and future work

- Full-dataset performance and memory benchmarking are pending.
- The current ranking algorithm is a basic frequency and position-based implementation. Final metadata-based ranking remains to be integrated.
- Concurrent query processing requires further development.
- The decoded-cache budget represents cached barrel allocations, not total application memory.
- Temporary storage-layer allocations may increase peak process memory.
- Semantic search, autocomplete and dynamic document indexing are separate project components.
