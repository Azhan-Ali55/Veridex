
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

The inverted index has been compiled and tested using GCC and Microsoft Visual C++ against the included 500-document sample. Full-dataset performance and memory usage are yet to be benchmarked.

## Barrel storage

Reads and writes barrel files and the barrel manifest. A barrel holds the posting lists for a contiguous range of wordIDs, so a query can load only the barrels it needs. The exact file layout is in [DESIGN.md](DESIGN.md).

**Files:** `engine/barrel_types.hpp` (shared structures), `engine/barrel_storage.hpp/.cpp` (save, load and validation).

**API:**
- `saveBarrel` / `saveManifest`: write to `<path>.tmp`, then move into place, so a failed save never damages an existing file.
- `loadBarrel(path, expected, out, error)`: validates the file and cross-checks it against its manifest entry. On failure it returns false with a message and leaves `out` untouched.
- `loadManifest(path, out, error)`: same rules.

**What load() rejects:** wrong magic or version, files that are too short or too long for what the header says (checked before allocating memory), absurd counts, a directory that does not start at 0, decreases, or does not end at the posting count, postings not sorted by docID, tf of 0, field counts above tf, position offsets that are wrong or run past the array, positions that are not ascending, manifests with gaps or overlaps in the word ranges, unsafe file names (`/`, `\`, `:`, `..`), and any disagreement between a barrel and its manifest entry (word range, counts, file size).

**Tests** (from the repo root; no dataset needed):

```bash
g++ -std=c++11 -O2 -Iengine tests/test_barrel_storage.cpp engine/barrel_storage.cpp -o engine/test_barrel_storage.exe
./engine/test_barrel_storage.exe

g++ -std=c++11 -O2 -Iengine tests/test_barrel_load.cpp engine/barrel_storage.cpp -o engine/test_barrel_load.exe
./engine/test_barrel_load.exe

g++ -std=c++11 -O2 -Iengine tests/test_barrel_corruption.cpp engine/barrel_storage.cpp -o engine/test_barrel_corruption.exe
./engine/test_barrel_corruption.exe
```

| Test | Covers | Result |
|---|---|---|
| `test_barrel_storage` | saving, atomic replace, refusing inconsistent data | 28 checks, 0 failed |
| `test_barrel_load` | save/load round trip, missing files, manifest mismatch | 18 checks, 0 failed |
| `test_barrel_corruption` | wrong magic and version, truncated and extended files, bad offsets, bad manifests | 57 checks, 0 failed |

**Sample barrels:** `sample/sample_barrels/` holds a tiny synthetic index (3 barrels, 8 words, 5 documents, one empty word) for testing the barrel manager. Regenerate it with:

```bash
g++ -std=c++11 -O2 -Iengine tests/make_sample_barrels.cpp engine/barrel_storage.cpp -o engine/make_sample_barrels.exe
./engine/make_sample_barrels.exe sample/sample_barrels
```

**Limitations:**
- `loadBarrel` reads the whole file into memory before decoding, so peak memory is about twice the barrel size. This is fine for barrels of tens of MB.
- The format has no checksum. The loader guarantees that counts and offsets are in range and that postings are consistent, but it cannot detect a changed value that is still valid.
- Not yet tested with barrels built from the full dataset.

## Barrel builder

Splits the inverted index into barrels so a query can load only the barrels it needs. It reads `inverted_index.bin` and writes a set of barrel files plus `manifest.bin`, using the storage layer described above.

**Files:** `engine/barrel_builder.hpp/.cpp` (partitioning and build), `engine/main_barrels.cpp` (build command), `tests/test_barrel_equivalence.cpp` (end-to-end check).

**Partitioning:** words are processed in wordID order, and each barrel covers a contiguous range of wordIDs. A new barrel starts when adding the next word would push the current one past the target size (default 32 MB). Partitioning is by size, not by word count, because common words get low wordIDs and have the longest posting lists, so a fixed number of words per barrel would put most of the data in barrel 0. Two rules follow:
- A word's postings are never split across barrels. A single very large word gets a barrel of its own, which may exceed the target.
- Each barrel is written as soon as it is full, so the whole index is never copied in memory.

**Position rebasing:** in `inverted_index.bin` each posting's `positionOffset` points into that word's own positions list. In a barrel it must point into the barrel's positions array, so the builder adds the number of positions already in the barrel when it copies a word. Raw posting bytes therefore differ from the original index, and the equivalence test compares resolved content instead.

**Output:** `barrel_NNNN.bin` files and `manifest.bin`, written to the folder given as the second argument (for example `barrels` or `barrels_sample`). The builder creates that folder if its parent folder exists (one level only), so create nested folders first. After writing each barrel it checks the file size against the expected layout and stops with an error if the builder and storage layer disagree. This check prints nothing when it passes.

**Build** (from the repo root; `inverted_index.bin` must be built first):

```
g++ -std=c++11 -O2 -Iengine engine/main_barrels.cpp engine/barrel_builder.cpp engine/barrel_storage.cpp engine/inverted_index.cpp engine/forward_index.cpp engine/lexicon.cpp -o engine/build_barrels.exe -lpsapi
./engine/build_barrels.exe inverted_index.bin barrels 32
```

Arguments: `<inverted_index.bin> <barrel_output_dir> [target_barrel_MB=32]`. Use a fresh output folder for each target size. `-lpsapi` is needed on Windows for the peak memory measurement; drop it on Linux and macOS.

**Build using Visual Studio (MSVC):**

```powershell
cl /EHsc /O2 /std:c++14 /Iengine engine\main_barrels.cpp engine\barrel_builder.cpp engine\barrel_storage.cpp engine\inverted_index.cpp engine\forward_index.cpp engine\lexicon.cpp /Fe:engine\build_barrels.exe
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

| Metric | Result |
|---|---:|
| Words | 30,648 |
| Barrels | 1 |
| Oversized barrels | 0 |
| Total postings | 230,561 |
| Word positions | 1,529,717 |
| Total disk size | 10.35 MB |
| Build time | 0.10 s |
| Peak memory (index loaded) | 17.06 MB |
| Peak memory (after build) | 30.57 MB |

**Limitations:**
- The builder loads the whole inverted index before splitting it, so peak memory is roughly the full index plus one barrel. It runs offline, and queries never load the full index.
- The 500-document sample fits in a single 32 MB barrel. Multi-barrel splitting and the full dataset are yet to be benchmarked.

## Data

Source: [FederalRegister.gov API](https://www.federalregister.gov/developers/documentation/api/v1) (Office of the Federal Register, NARA), public domain.

Downloader: `scripts/download_fr.py`
