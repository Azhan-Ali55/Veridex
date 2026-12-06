
# Veridex design

## Pipeline
- `docs.jsonl` means the input corpus file you pass in (e.g. `data/docs.jsonl` or `sample/sample_500.jsonl`).
- docs.jsonl -> Lexicon (word -> wordID) -> `lexicon.txt`
- docs.jsonl + lexicon -> ForwardIndex (docID -> wordID, tf) -> `forward_index.bin`
- Build the lexicon first: the forward index resolves every word through it.
- Both must be built from the SAME corpus file.

## docIDs (shared by every component)
- docIDs are 0,1,2,... assigned to valid JSON objects in file order.
- Blank lines and invalid JSON lines are skipped and do NOT consume a docID.
- Every component that numbers documents must use this exact rule.

## Lexicon

### Tokenizer (one shared function: `Lexicon::tokenize`)
- Lowercase; a word is a run of letters/digits (a-z, 0-9); everything else is a separator.
- Drop tokens shorter than 2 or longer than 30 characters.
- NO stopword removal (the spec requires queries like "data structures and algorithms" to match "and").
- Index title, abstract and text. Strip the boilerplate header at the start of `text` (`Lexicon::cleanBody`).
- A missing, null or non-string field counts as an empty string.
- The query side must call the same tokenizer.

### IDs
- wordID: 0,1,2,... in order of first appearance.

### File
- lexicon.txt: `wordID<TAB>word`
- IDs must be 0..N-1 in order; empty or duplicate words are rejected on load.

## Forward index

### Content
- For each docID: a list of `(wordID, tf)` pairs, sorted by wordID, each wordID once, tf >= 1.
- For each docID: document length in tokens = sum of its tf values (used for ranking).
- Indexes exactly what the lexicon indexes (title, abstract, cleaned text).
- Stores no metadata (title, date, ...); that belongs to a separate document store.
- A token missing from the lexicon means the lexicon is stale; the driver refuses to save.

### File
- forward_index.bin, little-endian:
  - magic `FWDIDX03` (8 bytes)
  - docCount (uint32)
  - entryCount (uint64)
  - doc table: per document `termCount` (uint32), `length` (uint32)
  - entries: per document, in docID order, `wordID` (uint32), `tf` (uint32)
- File size is fixed by docCount and entryCount; load() checks it before allocating.
- load() rejects the file if wordIDs are not ascending, tf is 0, or length != sum of tf. The existing index is left untouched.
- save() writes `<path>.tmp` and then moves it into place.
- Change the magic whenever the layout changes.

## Barrels

### Barrel file (`barrel_NNNN.bin`)
- Little-endian, magic `BARREL01` (8 bytes). Change the magic whenever the layout changes.
- Header (32 bytes): magic, version, barrelID, firstWordID, wordCount, postingCount, positionCount (each a uint32 after the magic).
- Word directory: `wordCount + 1` uint32 values. Entry `i` is the index of word `i`'s first posting; the last entry equals postingCount.
- Postings: `postingCount` records of 5 uint32 each (docID, tf, positionOffset, titleTF, abstractTF), grouped by word, sorted by docID within a word.
- Positions: `positionCount` uint32 values.
- `positionOffset` is local to the barrel. A word's positions are contiguous, so a posting's positions are `positions[positionOffset .. positionOffset + tf)`.
- File size is fixed by the header: `32 + 4*(wordCount+1) + 20*postingCount + 4*positionCount`. load() checks this before allocating.

### Manifest (`manifest.bin`)
- Magic `BARMAN01`, then version, totalWords, docCount, barrelCount (uint32 each).
- Per barrel: file name length (uint32), file name, firstWordID, lastWordID (inclusive), then postingCount, positionCount and fileBytes (uint64 each).
- Barrels cover word IDs 0..totalWords-1 with no gaps or overlaps.
- File names must not contain `/`, `\`, `:` or `..`.

### Barrel builder
- Input: `inverted_index.bin`. Output: `barrel_NNNN.bin` files plus `manifest.bin` in one folder.
- Words are processed in wordID order. Each barrel covers a contiguous range of wordIDs.
- Partition by size, not by word count. Common words get low wordIDs and have the longest posting lists, so a fixed number of words per barrel would put most of the data in barrel 0.
- A barrel is closed before adding a word would push it past the target size (default 32 MB). A barrel with no words yet always accepts the next word, so one very large word gets a barrel of its own and may exceed the target.
- A word adds `4 + 20*postings + 4*positions` bytes to a barrel, on top of the fixed header (32) and the closing directory entry (4).
- Position offsets in `inverted_index.bin` are relative to each word's own positions list. The builder rebases them: new offset = positions already in the barrel + old offset. Raw posting bytes therefore differ from the original index, so correctness is checked on resolved content (docID, tf, titleTF, abstractTF, positions).
- Each barrel is written as soon as it is full. After writing, its file size is checked against the size computed from the layout above.
- Barrels are named `barrel_0000.bin`, `barrel_0001.bin`, ... in wordID order, and `manifest.bin` is written last.

### Rules
- A word's postings are never split across barrels.
- save() writes `<path>.tmp` and then moves it into place.
- load() rejects the file on any inconsistency and leaves the caller's data untouched.

## Barrel Manager

### Objective
- Retrieve posting lists without loading the complete inverted index into RAM.
- Load only the barrels required by a search query.
- Reuse previously loaded barrels to reduce repeated file operations.
- Preserve all original posting information and resolved word positions.
- Use the existing Barrel Builder and Barrel Storage interfaces without modifying the original indexing components.

### Source files
- `engine/barrel_manager.hpp`: public interface, posting views, cache structures and statistics.
- `engine/barrel_manager.cpp`: manifest routing, selective loading, LRU caching and memory management.
- `engine/main_search.cpp`: interactive search demonstration.
- `tests/test_barrel_manager.cpp`: correctness, caching and equivalence tests.

### Query pipeline

    User query
        |
        v
    Lexicon tokenizer
        |
        v
    WordIDs
        |
        v
    Barrel Manager
        |
        v
    Manifest lookup (binary search)
        |
        v
    LRU cache lookup
        |
        +-- Cache hit --> Existing barrel
        |
        +-- Cache miss --> Barrel Storage
                               |
                               v
                           Cache insertion
        |
        v
    Zero-copy posting views
        |
        v
    Document intersection
        |
        v
    Ranking
        |
        v
    Search results

### Manifest routing
- The manager loads `manifest.bin` during initialization.
- No barrel files are loaded at startup.
- Manifest entries are ordered by contiguous wordID ranges.
- Binary search determines which barrel contains the requested wordID.
- Invalid or out-of-range wordIDs are handled safely.
- Only the required barrel is loaded through the existing storage interface.

Let `B` be the number of barrels. Barrel identification requires O(log B) time.

### Posting retrieval
- After locating the required barrel, the local word index is calculated as:

      localWord = wordID - firstWordID

- The posting range is obtained from the existing word directory:

      start = wordStart[localWord]
      end = wordStart[localWord + 1]

- The document frequency of the word is:

      df = end - start

- Posting records remain sorted by docID.
- All positions are accessed through the existing barrel-level positions array.
- Position offsets are already rebased by the Barrel Builder and must not be rebased again by the manager.

For a posting `p`, its positions are accessed using:

    positions[p.positionOffset + i]

where `i` ranges from 0 to `p.tf - 1`.

### Zero-copy posting views
- Posting lists are returned as lightweight views over loaded barrel data.
- A posting view stores shared ownership of the barrel and the start and end indices of the requested posting list.
- Posting records and position arrays are not copied into separate vectors.
- Shared ownership ensures that the underlying barrel remains valid while its data is being accessed.
- This avoids unnecessary allocations, particularly for words with large posting lists.

### Data structures
- `vector`: stores manifest entries, posting records and positions.
- `unordered_map`: provides average O(1) lookup of cached barrels.
- `list`: maintains the order of barrel usage for LRU eviction.
- `shared_ptr`: maintains ownership and lifetime of loaded barrel data.
- Binary search: identifies the required barrel using wordID ranges.

### LRU cache
- The manager uses a Least Recently Used (LRU) cache.
- Cache capacity is measured in bytes rather than the number of barrels.
- The decoded-cache budget is configurable.
- A hash map provides access to cached barrels.
- A doubly linked list maintains the access order.
- The most recently used barrel is moved to the front of the list.
- The least recently used unpinned barrel is selected for eviction.
- Multiple words belonging to the same cached barrel do not require additional file reads.

Cache access procedure:

1. Identify the required barrel using the manifest.
2. Check whether the barrel exists in the cache.
3. On a cache hit, update its access order and return the requested posting view.
4. On a cache miss, load the barrel using the storage layer.
5. Evict unpinned least-recently-used barrels when additional cache space is required.
6. Insert the loaded barrel into the cache.
7. Return the requested posting view.

### Memory accounting
- The decoded memory usage of cached barrels is calculated using their allocated vector capacities.
- The calculation accounts for posting records, positions, word directory entries and the barrel data structure.
- The configured decoded-cache budget limits retained cached barrel allocations.
- If a requested barrel cannot fit within the budget, the manager reports an error.
- Temporary storage-layer allocations, the lexicon, query data and other process allocations are not fully represented by the decoded-cache budget.
- Peak process memory is measured separately.

### Query pinning
- Barrels required by an active query are protected from eviction.
- Query lifecycle management ensures that required barrels remain available throughout query processing.
- Shared ownership protects posting-view lifetime.
- When a query finishes, its query-specific pins are released.
- A barrel can remain protected while an external posting view still owns it.
- If insufficient cache space is available because required barrels are pinned, the manager reports an error instead of silently exceeding the decoded-cache budget.

### Query processing
- Queries are tokenized using the existing `Lexicon::tokenize()` function.
- Query tokens are converted into wordIDs using the existing lexicon.
- Single-word queries retrieve the corresponding posting list.
- Multi-word queries use intersection of posting lists sorted by docID.
- A document must contain all query words to appear in the multi-word AND search results.
- Unknown query words are handled without loading the complete inverted index.
- The search demonstration ranks matching documents using term frequency, field frequencies and word-position information.
- The complete metadata-based ranking system will be integrated separately.

### Posting compatibility
- The Barrel Manager uses the existing `BarrelPosting` and `BarrelData` structures.
- The original inverted index structures remain unchanged.
- Barrel-local position offsets are interpreted according to the existing barrel format.
- Correctness is determined by comparing resolved posting information rather than raw offset values.

The following information is preserved:
- docID
- tf
- titleTF
- abstractTF
- Resolved word positions

### Error handling
- Invalid manifest data is rejected.
- Missing barrel files are reported.
- Corrupted barrel files are rejected through storage validation.
- Loaded barrel identity is checked.
- Invalid wordID requests are handled safely.
- Requests exceeding the available decoded-cache budget are rejected.
- Failed barrel retrieval must not be treated as a successful empty posting list.

### Monitoring and statistics

The manager records the following statistics:
- `barrelsLoaded`: number of successfully loaded barrels.
- `cacheHits`: requests served from cached barrels.
- `cacheMisses`: requests requiring barrel loading.
- `bytesLoaded`: bytes loaded from barrel files.
- `evictions`: number of cached barrels evicted.
- Decoded-cache memory usage.
- Query execution time.
- Peak process memory.

These measurements demonstrate selective loading and cache effectiveness.

### Complexity

Let:
- B = total number of barrels.
- C = number of cached barrels.
- n and m = lengths of two posting lists.

| Operation | Time complexity |
|---|---|
| Manifest barrel identification | O(log B) |
| Cache lookup | O(1) average |
| LRU order update | O(1) |
| Posting access | O(1) |
| Position access | O(1) |
| Eviction candidate search | O(C) worst case |
| Intersection of two sorted posting lists | O(n + m) |

- Manifest memory usage: O(B).
- Cache management metadata: O(C).
- Decoded cached barrel memory is bounded by the configured cache budget.
- Barrel loading time depends on the requested barrel's file size.
- Multiple evictions may be required for a single cache insertion.

### Correctness testing

The Barrel Manager is tested using synthetic barrel files and the original inverted index generated from the 500-document sample dataset.

Synthetic tests cover:
- Manifest-only startup.
- Binary search routing.
- Selective barrel loading.
- Posting retrieval.
- Zero-copy posting views.
- Cache hits and misses.
- LRU eviction.
- Query pinning.
- Posting-view lifetime.
- Empty posting lists.
- Invalid wordIDs.
- Cache memory limits.
- Oversized barrel handling.
- Missing and corrupted barrels.

Real-index equivalence tests compare the original inverted index against the posting information retrieved through the Barrel Manager.

### Test results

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

The tests confirm that original document IDs, term frequencies, field frequencies and resolved word positions are preserved.

### Performance measurements

Testing environment:
- Windows.
- Microsoft Visual C++ compiler.
- 500-document Federal Register sample.
- 22 barrels.
- 0.5 MiB target barrel size.
- 4 MiB decoded-cache budget.

| Metric | Two-word query | Repeated query | Five-word query |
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

Queries used:
- `federal regulation`
- `federal government environmental protection agency`

The initial two-word measurement was taken with one required barrel already cached.

Repeating the two-word query resulted in:
- 100% cache hit rate.
- Zero additional barrel-file reads.
- Approximately 46.9x faster query execution in these measurements.
- Identical matching documents and ranking scores.

### Limitations and future work
- Full-dataset performance and memory benchmarking remain pending.
- The sample results do not establish full-scale performance compliance.
- The current ranking algorithm uses basic frequency and position information.
- Final metadata-based ranking remains to be integrated.
- Concurrent query processing requires further development.
- Temporary storage-layer allocations can increase peak process memory beyond the decoded-cache budget.
- Semantic search, autocomplete and dynamic document indexing are separate project components.
