# Veridex

A search engine built with C++ and Python, indexing the U.S. Federal Register.

## Run the application

Requirements: a C++11 compiler (`g++`), Python 3.10+, Node 18+ (frontend only).

```bash
pip install -r requirements.txt

# 1. Get the full corpus (>= 45,000 documents; needs access to federalregister.gov)
python scripts/download_fr.py --start 2023-01-01 --end 2025-12-31 --limit 60000 --contact you@example.com
#    -> data/docs.jsonl   (resumable; re-run if interrupted)

# 2. Build the full index (compiles the C++ tools, validates the corpus, builds everything)
python scripts/build_index.py            # -> data/full_index/   (refuses a corpus under 45,000 docs)
#    If data/glove/glove-wiki-gigaword-100.gz is absent the semantic step is skipped; add it afterwards with:
python scripts/build_semantic.py --download --index data/full_index   # GloVe 100d, enables /semantic

# 3. Frontend
cd frontend && npm install && npm run build && cd ..

# 4. Serve API + UI on http://localhost:8000
python -m uvicorn api.api:app --port 8000
```

Frontend development server: `cd frontend && npm run dev` (http://localhost:5173, talks to the API on port 8000; set `VITE_API_URL` in `frontend/.env` to change it).

The API never falls back to the 500-document sample. If `data/full_index` is missing, incomplete or holds fewer than 45,000 documents, every data endpoint answers `503` with the reason, and the UI shows it. For development only, `VERIDEX_ALLOW_SMALL=1 VERIDEX_DATA=<index dir>` serves a smaller index and the UI then shows a "development index" banner.

| Variable | Default | Meaning |
| --- | --- | --- |
| `VERIDEX_DATA` | `data/full_index` | index directory |
| `VERIDEX_MIN_DOCS` | `45000` | minimum documents for a "full" index |
| `VERIDEX_ALLOW_SMALL` | unset | development only: accept fewer documents |
| `VERIDEX_CACHE_MB` | engine default | mapped-barrel cache budget |
| `VERIDEX_THREADS` | engine default | search worker threads |
| `VERIDEX_CORS_ORIGINS` | Vite dev origins | comma-separated allowed origins |
| `VERIDEX_FRONTEND` | `frontend/dist` | directory served at `/` |

### API

`GET /health`, `/stats`, `/facets`, `/autocomplete?q=`, `/search?q=&agency=&type=&date_from=&date_to=&offset=&limit=`, `/semantic` (same parameters), `/browse?sort=date_desc|date_asc|agency&...`, and `POST /documents` (form fields), `/documents/text` (plain text, first line = title), `/documents/upload` (JSON object, array or JSON Lines, at most 500 documents / 50 MB). Interactive docs at `/docs`.

### Search behaviour

* Keyword search is a true AND of all query words (not OR), ranked by BM25 (title x3, abstract x2) plus a word-proximity bonus and a small document-type / recency bonus. Agency, type and date filters are hard filters.
* Semantic search expands each query word with its nearest GloVe neighbours (precomputed offline by `scripts/build_semantic.py` into `semantic_neighbors.tsv`; similarity >= 0.6, weight 0.6 x similarity). A document matches when every query word, or one of its neighbours, occurs; if nothing matches, one word is made optional and the response says so. No external API or LLM is used.
* Autocomplete is a flat-array trie ranked by document frequency.
* Added documents are tokenized outside the lock, published under a brief exclusive lock (searches are never blocked during indexing), saved to `added_docs.jsonl` in the index directory and replayed at startup.

### Tests

```bash
bash tests/run_all.sh     # builds a small development index, then runs all C++ and engine-protocol tests (17 suites)
```

`tests/test_search.cpp` compares the memory-mapped reader with the reference barrel manager for every word, and the AND ranker with a brute-force scan.

### Deployment

Not deployed from this repository; no URL is claimed. The API serves the built frontend itself, so one process (`uvicorn`) behind any reverse proxy is enough. The server needs the compiled `engine/search_engine` (built by `scripts/build_index.py`) and the index directory.

### Known limitations

* `engine/mapped_index.cpp` uses `mmap` (POSIX). A plain-read fallback exists for other platforms but is untested.
* The semantic neighbour table covers words with document frequency between 3 and 40 % of the corpus; very rare and stop-like words are not expanded.
* Index updates from the UI are held in memory and in `added_docs.jsonl`; they are not merged into the barrels.

## Components

| Component              | Source                      | What it does                                                                       | Output                                              |
| ---------------------- | --------------------------- | ---------------------------------------------------------------------------------- | --------------------------------------------------- |
| Downloader             | `scripts/download_fr.py`    | Fetches Federal Register documents                                                 | `data/docs.jsonl`                                   |
| Lexicon builder        | `engine/lexicon.cpp`        | Maps each word to a wordID                                                         | `lexicon.txt`                                       |
| Forward index builder  | `engine/forward_index.cpp`  | Maps each docID to a document record                                               | `forward_index.bin`                                 |
| Inverted index builder | `engine/inverted_index.cpp` | Maps each wordID to documents containing that word, with frequencies and positions | `inverted_index.bin`                                |
| Barrel storage         | `engine/barrel_storage.cpp` | Saves, loads and validates barrel files and the manifest                           | Used by the barrel builder and manager              |
| Barrel builder         | `engine/barrel_builder.cpp` | Splits the inverted index into barrels of contiguous wordIDs                       | `barrel_NNNN.bin`, `manifest.bin`                   |
| Barrel Manager         | `engine/barrel_manager.cpp` | Loads only the barrels a query needs, with an LRU cache                            | Posting lists for search (`engine/main_search.cpp`) |
| Memory-mapped reader   | `engine/mapped_index.cpp`   | mmap barrel reader with a thread-safe LRU cache (used by the server)               | Posting views for search                            |
| Ranker                 | `engine/ranker.cpp`         | AND / semantic search, BM25 + proximity, top-K                                     | Used by `engine/main_engine.cpp`                    |
| Search server          | `engine/main_engine.cpp`    | Multi-threaded JSON-lines process the API talks to                                 | `engine/search_engine`                              |

## Quick start

All commands run from the repo root. The examples use the included 500-document sample (`sample/sample_500.jsonl`).

### Lexicon

```bash
g++ -std=c++11 -O2 engine/main_lexicon.cpp engine/lexicon.cpp -o engine/lexicon.exe
./engine/lexicon.exe sample/sample_500.jsonl lexicon.txt
```

Output: `lexicon.txt`, one `wordID<TAB>word` per line. Tokenizer rules are in DESIGN.md.

**Earlier lexicon benchmark (48,341 documents):** 361,353 unique words, 40 s, 124 MB peak RAM. See the full-scale barrel verification below for the later 48,266-document corpus.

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

| Metric             |                      Result |
| ------------------ | --------------------------: |
| Documents indexed  |                         500 |
| Unique words       |                      30,648 |
| Posting lists      |                      30,648 |
| Total postings     |                     230,561 |
| Word positions     |                   1,529,717 |
| Invalid JSON lines |                           0 |
| Index size         | 10,053,044 bytes (9.59 MiB) |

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
cl /EHsc /O2 /std:c++14 /Iengine tests\test_inverted_index.cpp engine\inverted_index.cpp engine\forward_index.cpp engine\lexicon.cpp /Fe:engine\test_inverted.exe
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

The inverted index has been compiled and tested using GCC and Microsoft Visual C++ against the included 500-document sample. Full-scale barrel equivalence has also been verified against the inverted index of 48,266 documents (see below). Standalone inverted-index construction time and peak memory for that corpus are not reported here.

## Barrel storage

Reads and writes barrel files and the barrel manifest. A barrel holds the posting lists for a contiguous range of wordIDs, so a query can load only the barrels it needs. The exact file layout is in DESIGN.md.

**Files:** `engine/barrel_types.hpp` (shared structures), `engine/barrel_storage.hpp/.cpp` (save, load and validation).

**API:**

- `saveBarrel` / `saveManifest`: write to `<path>.tmp`, then move into place, so a failed save never damages an existing file.
- `loadBarrel(path, expected, out, error)`: validates the file and cross-checks it against its manifest entry. On failure it returns false with a message and leaves `out` untouched.
- `loadManifest(path, out, error)`: same rules.

**What load() rejects:** wrong magic or version, files that are too short or too long for what the header says (checked after reading the raw file and before allocating decoded barrel arrays), absurd counts, a directory that does not start at 0, decreases, or does not end at the posting count, postings not sorted by docID, tf of 0, field counts above tf, position offsets that are wrong or run past the array, positions that are not ascending, manifests with gaps or overlaps in the word ranges, unsafe file names (`/`, `\`, `:`, `..`), and any disagreement between a barrel and its manifest entry (word range, counts, file size).

**Tests** (from the repo root; no dataset needed):

```bash
g++ -std=c++11 -O2 -Iengine tests/test_barrel_storage.cpp engine/barrel_storage.cpp -o engine/test_barrel_storage.exe
./engine/test_barrel_storage.exe

g++ -std=c++11 -O2 -Iengine tests/test_barrel_load.cpp engine/barrel_storage.cpp -o engine/test_barrel_load.exe
./engine/test_barrel_load.exe

g++ -std=c++11 -O2 -Iengine tests/test_barrel_corruption.cpp engine/barrel_storage.cpp -o engine/test_barrel_corruption.exe
./engine/test_barrel_corruption.exe
```

| Test                     | Covers                                                                            | Result              |
| ------------------------ | --------------------------------------------------------------------------------- | ------------------- |
| `test_barrel_storage`    | saving, atomic replace, refusing inconsistent data                                | 28 checks, 0 failed |
| `test_barrel_load`       | save/load round trip, missing files, manifest mismatch                            | 18 checks, 0 failed |
| `test_barrel_corruption` | wrong magic and version, truncated and extended files, bad offsets, bad manifests | 57 checks, 0 failed |

**Sample barrels:** `sample/sample_barrels/` holds a tiny synthetic index (3 barrels, 8 words, 5 documents, one empty word) for testing the barrel manager. Regenerate it with:

```bash
g++ -std=c++11 -O2 -Iengine tests/make_sample_barrels.cpp engine/barrel_storage.cpp -o engine/make_sample_barrels.exe
./engine/make_sample_barrels.exe sample/sample_barrels
```

**Limitations:**

- `loadBarrel` reads the whole file into memory before decoding, so peak memory is about twice the barrel size. This is fine for barrels of tens of MB.
- The format has no checksum. The loader guarantees that counts and offsets are in range and that postings are consistent, but it cannot detect a changed value that is still valid.
- Full-scale barrel loading has been verified through the Barrel Manager equivalence test (see below).

## Barrel builder

Splits the inverted index into barrels so a query can load only the barrels it needs. It reads `inverted_index.bin` and writes a set of barrel files plus `manifest.bin`, using the storage layer described above.

**Files:** `engine/barrel_builder.hpp/.cpp` (partitioning and build), `engine/main_barrels.cpp` (build command), `tests/test_barrel_equivalence.cpp` (end-to-end check).

**Partitioning:** words are processed in wordID order, and each barrel covers a contiguous range of wordIDs. A new barrel starts when adding the next word would push the current one past the target size (default 32 MB). Partitioning is by size, not by word count, because common words get low wordIDs and have the longest posting lists, so a fixed number of words per barrel would put most of the data in barrel 0. Two rules follow:

- A word's postings are never split across barrels. A single very large word gets a barrel of its own, which may exceed the target.
- Each barrel is written as soon as it is full, so the whole index is never copied in memory.

**Position rebasing:** in `inverted_index.bin` each posting's `positionOffset` points into that word's own positions list. In a barrel it must point into the barrel's positions array, so the builder adds the number of positions already in the barrel when it copies a word. Raw posting bytes therefore differ from the original index, and the equivalence test compares resolved content instead.

**Output:** `barrel_NNNN.bin` files and `manifest.bin`, written to the folder given as the second argument (for example `barrels` or `barrels_small`). The builder creates that folder if its parent folder exists (one level only), so create nested folders first. After writing each barrel it checks the file size against the expected layout and stops with an error if the builder and storage layer disagree. This check prints nothing when it passes.

**Build** (from the repo root; `inverted_index.bin` must be built first):

```
g++ -std=c++11 -O2 -Iengine engine/main_barrels.cpp engine/barrel_builder.cpp engine/barrel_storage.cpp engine/inverted_index.cpp engine/forward_index.cpp engine/lexicon.cpp -o engine/build_barrels.exe -lpsapi
./engine/build_barrels.exe inverted_index.bin barrels 32
```

Arguments: `<inverted_index.bin> <barrel_output_dir> [target_barrel_MB=32]`. Use a fresh output folder for each target size. `-lpsapi` is needed on Windows for the peak memory measurement; drop it on Linux and macOS.

**Build using Visual Studio (MSVC):**

```powershell
cl /EHsc /O2 /std:c++14 /Iengine engine\main_barrels.cpp engine\barrel_builder.cpp engine\barrel_storage.cpp engine\inverted_index.cpp engine\forward_index.cpp engine\lexicon.cpp /Fe:engine\build_barrels.exe /link Psapi.lib
.\engine\build_barrels.exe inverted_index.bin barrels 32
```

**Output of the build command:** word, barrel and oversized-barrel counts, total postings and positions, total disk size, min and max barrel size, per-barrel sizes, build time, and peak memory (after loading the index and after the build).

**Testing:**

The equivalence test loads every barrel through `loadBarrel` and compares it with the original inverted index. For every word it checks docID, tf, title frequency, abstract frequency and the resolved positions. It also checks that word ranges are contiguous, that no posting is lost or duplicated, and that total postings and positions match.

```bash
g++ -std=c++11 -O2 -Iengine tests/test_barrel_equivalence.cpp engine/barrel_storage.cpp engine/inverted_index.cpp engine/forward_index.cpp engine/lexicon.cpp -o engine/test_barrel_equivalence.exe
./engine/test_barrel_equivalence.exe inverted_index.bin barrels
```

Using Visual Studio (MSVC):

```powershell
cl /EHsc /O2 /std:c++14 /Iengine tests\test_barrel_equivalence.cpp engine\barrel_storage.cpp engine\inverted_index.cpp engine\forward_index.cpp engine\lexicon.cpp /Fe:engine\test_barrel_equivalence.exe
.\engine\test_barrel_equivalence.exe inverted_index.bin barrels
```

**Test results (500-document sample, 32 MB target):**

```
Barrel equivalence test passed.
Barrels: 1
Words verified: 30648
Postings verified: 230561
Positions verified: 1529717
```

**Sample dataset (500 documents, 32 MB target):**

| Metric                     |    Result |
| -------------------------- | --------: |
| Words                      |    30,648 |
| Barrels                    |         1 |
| Oversized barrels          |         0 |
| Total postings             |   230,561 |
| Word positions             | 1,529,717 |
| Total disk size            |  10.35 MB |
| Build time                 |    0.10 s |
| Peak memory (index loaded) |  17.06 MB |
| Peak memory (after build)  |  30.57 MB |

**Limitations:**

- The builder loads the whole inverted index before splitting it, so peak memory is roughly the full index plus one barrel. It runs offline, and queries never load the full index.
- Multi-barrel partitioning was successfully verified on the 500-document dataset using a 0.5 MiB barrel target, producing 22 barrels. All 2,082,789 Barrel Manager equivalence checks passed. Full-scale barrel retrieval and equivalence results are reported below; standalone builder construction time and peak memory for the full corpus are not reported here.

## Barrel Manager

The Barrel Manager provides efficient access to the inverted index by loading only the barrels required to process a search query. Instead of loading the complete inverted index into RAM, it uses the barrel manifest to identify and retrieve the relevant posting lists.

The manager works directly with the existing Barrel Builder and Barrel Storage implementations. No modifications were made to the original Lexicon, Forward Index or Inverted Index.

**Source files:**

| File                            | Purpose                                                                |
| ------------------------------- | ---------------------------------------------------------------------- |
| `engine/barrel_manager.hpp`     | Barrel Manager interface, posting views and cache structures           |
| `engine/barrel_manager.cpp`     | Manifest routing, selective loading, LRU caching and memory management |
| `engine/main_search.cpp`        | Interactive single-word and multi-word search                          |
| `tests/test_barrel_manager.cpp` | Automated correctness, caching and equivalence tests                   |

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

| Data structure                | Purpose                                         |
| ----------------------------- | ----------------------------------------------- |
| Vector                        | Manifest entries, posting records and positions |
| Hash map (`unordered_map`)    | Efficient cached-barrel lookup                  |
| Doubly linked list (`list`)   | Maintaining LRU access order                    |
| Shared pointer (`shared_ptr`) | Safe barrel ownership and posting-view lifetime |
| Binary search                 | Identifying the required barrel                 |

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

Using GCC, compile the barrel builder and the equivalence test as shown in Barrel builder, then generate barrels with a target size of 0.5 MiB and check them against the original index:

```bash
./engine/build_barrels.exe inverted_index.bin barrels_small 0.5
./engine/test_barrel_equivalence.exe inverted_index.bin barrels_small
```

Using Visual Studio, compile the existing Barrel Builder:

```powershell
cl /EHsc /O2 /std:c++14 /Iengine engine\main_barrels.cpp engine\barrel_builder.cpp engine\barrel_storage.cpp engine\inverted_index.cpp engine\forward_index.cpp engine\lexicon.cpp /Fe:engine\build_barrels.exe /link Psapi.lib
```

Then generate barrels with a target size of 0.5 MiB and check them against the original index (compile the equivalence test as shown in Barrel builder):

```powershell
.\engine\build_barrels.exe inverted_index.bin barrels_small 0.5
.\engine\test_barrel_equivalence.exe inverted_index.bin barrels_small
```

Equivalence test output for the 22 barrels:

```
Barrel equivalence test passed.
Barrels: 22
Words verified: 30648
Postings verified: 230561
Positions verified: 1529717
```

A smaller barrel size is used for the 500-document sample to ensure that the inverted index is divided into multiple barrels for selective-loading tests.

### Run the search demonstration

Run (bash):

```bash
./engine/search.exe lexicon.txt barrels_small 4
```

PowerShell:

```powershell
.\engine\search.exe lexicon.txt barrels_small 4
```

The last argument specifies a decoded-cache budget of 4 MiB.

Example queries, typed in this order. The selective-loading results below assume this order, because earlier queries leave barrels in the cache:

```
federal
federal regulation
federal regulation
federal government environmental protection agency
```

Repeating a query demonstrates cache reuse and avoids unnecessary barrel-file reads.

Use `:quit` to exit the search program.

### Synthetic testing

Run (bash):

```bash
./engine/test_barrel_manager.exe sample/sample_barrels
```

PowerShell:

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
- Missing barrel folder (no manifest) handling

Missing and corrupted barrel files are tested separately; see Missing-barrel testing.

### Real-index equivalence testing

The Barrel Manager was tested against the original inverted index generated from the included 500-document Federal Register sample.

Run (bash):

```bash
./engine/test_barrel_manager.exe barrels_small inverted_index.bin
```

PowerShell:

```powershell
.\engine\test_barrel_manager.exe barrels_small inverted_index.bin
```

Actual test output:

```
Real equivalence: 30648 words, 230561 postings, 1529717 positions, 22 barrel loads
PASS: 2082789 checks
```

**Test results:**

| Metric                               |    Result |
| ------------------------------------ | --------: |
| Documents indexed                    |       500 |
| Unique words verified                |    30,648 |
| Barrels verified                     |        22 |
| Postings verified                    |   230,561 |
| Positions verified                   | 1,529,717 |
| Synthetic checks passed              |        65 |
| Real-index equivalence checks passed | 2,082,789 |
| Failed checks                        |         0 |

The equivalence tests confirm that the document IDs, term frequencies, field frequencies and resolved word positions retrieved through the Barrel Manager match the original inverted index.

### Missing-barrel testing

Delete one barrel from a copy of the synthetic barrels. The manager must report an error for that barrel and keep serving the others. Use a fresh `barrels_broken` directory (or another unused directory name); do not modify the original sample files.

Run (bash):

```bash
cp -r sample/sample_barrels barrels_broken
rm barrels_broken/barrel_0000.bin
./engine/test_barrel_manager.exe barrels_broken --expect-load-error
```

PowerShell:

```powershell
Copy-Item -Recurse sample\sample_barrels barrels_broken
Remove-Item barrels_broken\barrel_0000.bin
.\engine\test_barrel_manager.exe barrels_broken --expect-load-error
```

Test output (path separators may differ):

```
Expected load error: Missing barrel or wrong file size: barrels_broken/barrel_0000.bin
PASS: 6 failure-isolation checks
```

The test also passes if `barrel_0000.bin` is damaged in a way that the manager rejects, for example a wrong magic number; the error then identifies the detected problem. Run against the intact `sample/sample_barrels`, this mode fails, because no load error occurs.

### Selective-loading demonstration

Each query prints the number of matches, the top 10 docIDs with scores, and one line of load statistics.

Two-word query, run after `federal`:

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
Barrels loaded: 1 | Hits: 1 | Misses: 1 | File bytes: 518640 | Evictions: 0 | Decoded cache bytes: 1025432 | Peak process bytes: 8695808 | Query ms: 3.470
```

The barrel for `federal` was already cached by the previous query, so only the barrel for `regulation` was loaded from disk. Run as the first query of a session, the same query loads 2 barrels (0 hits, 2 misses).

Repeating the same query (top results omitted here for brevity):

```
Matches: 89
Barrels loaded: 0 | Hits: 2 | Misses: 0 | File bytes: 0 | Evictions: 0 | Decoded cache bytes: 1025432 | Peak process bytes: 8695808 | Query ms: 0.074
```

Both required barrels were retrieved from the cache. The search results and ranking scores remained unchanged.

Five-word query:

```
federal government environmental protection agency
```

Output excerpt (top results omitted for brevity):

```
Matches: 21
Barrels loaded: 3 | Hits: 2 | Misses: 3 | File bytes: 1549448 | Evictions: 0 | Decoded cache bytes: 2574928 | Peak process bytes: 9945088 | Query ms: 7.719
```

Two of the five barrels it needs were already cached by the earlier queries, so only three were loaded from disk.

### Performance benchmarks

The following measurements were obtained on Windows using Microsoft Visual C++ and the included 500-document sample dataset, running the example queries in the order listed above.

| Metric               | Two-word query (after `federal`) | Repeated two-word query | Five-word query |
| -------------------- | -------------------------------: | ----------------------: | --------------: |
| Matching documents   |                               89 |                      89 |              21 |
| Query execution time |                         3.470 ms |                0.074 ms |        7.719 ms |
| Barrels loaded       |                                1 |                       0 |               3 |
| Cache hits           |                                1 |                       2 |               2 |
| Cache misses         |                                1 |                       0 |               3 |
| File bytes loaded    |                          518,640 |                       0 |       1,549,448 |
| Cache evictions      |                                0 |                       0 |               0 |
| Decoded cache bytes  |                        1,025,432 |               1,025,432 |       2,574,928 |
| Peak process memory  |                         8.29 MiB |                8.29 MiB |        9.48 MiB |

The repeated two-word query demonstrated:

- Approximately 46.9x faster execution in these measurements
- Approximately 97.87% reduction in query execution time
- 100% cache hit rate
- Zero additional barrel-file reads
- Identical matching documents and ranking scores

### Performance requirements

| Requirement                                    |           Project target |          Sample result |
| ---------------------------------------------- | -----------------------: | ---------------------: |
| Five-word query                                |            Under 1500 ms |               7.719 ms |
| RAM usage for datasets under 100,000 documents |             Maximum 2 GB | 9.48 MiB peak observed |
| Selective barrel loading                       |                 Required |               Verified |
| Multi-word AND searching                       |                 Required |               Verified |
| Posting equivalence                            | Required for correctness |               Verified |

These measurements demonstrate the functionality and efficiency of the Barrel Manager on the sample dataset. The next section reports full-scale verification on the later corpus.

### Full-scale barrel verification (6 December 2026)

The Federal Register corpus (2024–2025) was prepared using cached individual downloads and GovInfo bulk XML. The merge reported 48,266 unique valid documents, a median of 829 words and 75 missing or short records out of 48,341 metadata records. The full indexes and barrels were generated using Microsoft Visual C++ x64 on Windows.

| Metric | Result |
|---|---:|
| Valid unique documents | 48,266 |
| Median words per document | 829 |
| Unique indexed words | 376,052 |
| Postings | 22,719,435 |
| Positions | 137,899,115 |
| Barrels | 31 |
| Target barrel size | 32 MiB |
| Decoded cache budget | 256 MiB |
| Barrels loaded at startup | 0 |
| Equivalence checks passed | 184,466,147 |
| Failed checks | 0 |

The full-scale equivalence test passed twice. It loaded all 31 barrels and compared posting fields and resolved positions against the original inverted index.

| Query | Application cache | Matches | Barrel loads | Cache hits | Time |
|---|---|---:|---:|---:|---:|
| `federal` | Cold | 37,639 | 1 | 0 | 61.266 ms |
| `environmental protection agency` | Warm | 4,436 | 0 | 3 | 1.619 ms |
| `federal government environmental protection agency` | Cold | 2,133 | 5 | 0 | 293.611 ms |
| Same five-word query | Partially cached | 2,133 | 4 | 1 | 238.586 ms |
| Same five-word query | Warm | 2,133 | 0 | 5 | 2.056 ms |

The highest reported search-process peak memory was 246,579,200 bytes (approximately 235.16 MiB). The cold five-word query read 164,609,788 bytes from barrel files and used 164,610,068 decoded cache bytes. Repeating the five-word query required no further barrel-file loads and was approximately 142.8 times faster than the cold run.

The tested single-word and five-word queries meet the 500 ms and 1,500 ms latency targets, respectively. Observed search-process memory is below the 2 GB limit. Cold here means an empty application barrel cache, not necessarily an empty operating-system file cache. These are individual C++ search measurements, not comprehensive workload or end-to-end application benchmarks.

To reproduce the full-scale checks after building the indexes in `data/full_index` (using the same source and build commands above):

Bash:

```bash
./engine/test_barrel_manager.exe data/full_index/barrels data/full_index/inverted_index.bin
./engine/search.exe data/full_index/lexicon.txt data/full_index/barrels 256
```

PowerShell:

```powershell
.\engine\test_barrel_manager.exe data\full_index\barrels data\full_index\inverted_index.bin
.\engine\search.exe data\full_index\lexicon.txt data\full_index\barrels 256
```

Run `federal` and the five-word query in separate fresh search processes for cold-cache measurements, and repeat the five-word query in the same process for a warm-cache measurement. Full-corpus files are local artifacts; the repository includes the smaller reproducible sample.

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

- Full-scale C++ search benchmarks are reported above. End-to-end application benchmarking remains pending.
- The current ranking algorithm is a basic frequency and position-based implementation. Final metadata-based ranking remains to be integrated.
- Concurrent query processing requires further development.
- The decoded-cache budget represents cached barrel allocations, not total application memory.
- Temporary storage-layer allocations may increase peak process memory.
- Semantic search, autocomplete and dynamic document indexing are separate project components.

## Data

Source: [FederalRegister.gov API](https://www.federalregister.gov/developers/documentation/api/v1) (Office of the Federal Register, NARA), public domain.

Downloader: `scripts/download_fr.py`
