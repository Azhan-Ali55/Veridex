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
