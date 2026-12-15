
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

### Barrel manager
- Loads `manifest.bin` at startup. No barrel file is loaded until a query needs it.
- A wordID is routed to its barrel by binary search over the manifest's contiguous wordID ranges. Invalid or out-of-range wordIDs are handled safely.
- Within a barrel: `localWord = wordID - firstWordID`, and the word's postings are `postings[wordStart[localWord] .. wordStart[localWord + 1])`. Document frequency is the size of that range.
- A word's positions are `positions[positionOffset .. positionOffset + tf)`. `positionOffset` is already barrel-local (rebased by the builder), so the manager never rebases it again.
- Posting lists are returned as views over the loaded barrel (no copies). A view holds shared ownership of the barrel, so the data stays valid while the view exists, even if the barrel is evicted from the cache.
- The cache is LRU, with a configurable limit measured in decoded bytes, not in number of barrels. The limit covers cached barrel data only, not the lexicon, query data or temporary storage-layer allocations.
- Barrels used by the active query are pinned and cannot be evicted. If pinned barrels leave no room for a requested barrel, the manager reports an error instead of exceeding the limit.
- A failed load (missing file, corrupt file, barrel too large for the budget) is an error and is never returned as an empty posting list.
- Statistics kept: barrels loaded, cache hits, cache misses, bytes loaded, evictions. They are used to show that a query loads only the barrels it needs.
- Multi-word queries are AND queries: posting lists sorted by docID are intersected, and a document must contain every query word.

## Search server (added)

### Memory-mapped reader (`engine/mapped_index.*`)
Barrels are `mmap`ed read-only; a thread-safe LRU, bounded by mapped bytes, keeps recently used barrels. `MappedPostings` is a view over the postings of one word (no decoding, no copy) with a galloping `lowerBound`. On open, every barrel header is cross-checked against the manifest. `BarrelManager` stays as the reference loader for the equivalence tests.

### Ranker (`engine/ranker.*`)
* Candidate set: lists are intersected shortest-first with galloping search (true AND).
* Score: BM25 with title x3 and abstract x2 term frequencies, plus a proximity bonus from positions and a small metadata bonus (document type; recency relative to the newest document year, not the wall clock).
* Top-K with a heap; proximity is computed only for candidates that can still enter the top K (exact branch-and-bound).
* Filters (agency substring, type, date range) are applied before scoring.
* Semantic: each query word becomes a group (the word plus precomputed neighbours at weight 0.6 x similarity); AND across groups, relaxed by one group when empty.
* Documents added at run time live in a `DeltaIndex` searched together with the barrels.

### Trie (`engine/trie.*`)
Flat arrays, first-child/next-sibling. The top 8 words per prefix are precomputed up to depth 3; deeper prefixes use a bounded DFS. Ranked by document frequency.

### Process protocol (`engine/main_engine.cpp`)
One JSON object per line on stdin, one per line on stdout; requests carry an `id` that is echoed back, so replies may arrive out of order. Commands: `ping search semantic autocomplete browse facets stats add quit`. 2-4 worker threads share a `shared_timed_mutex`; `add` tokenizes outside the lock (`DeltaIndex::prepare`) and takes the exclusive lock only to `commit`. Limits: offset + limit <= 1000, at most 32 query words.
