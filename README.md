
# Veridex

A search engine built with C++ and Python, indexing the U.S. Federal Register.

## Live Demo

**Deployed on Oracle Cloud Infrastructure (OCI):** [Open Veridex](http://152.67.190.238/)

Explore keyword search, semantic search, document browsing and filtering.

## Features

- Keyword search using AND matching and BM25 ranking.
- Semantic search using precomputed GloVe word neighbours.
- Autocomplete using a trie.
- Document browsing, filtering and sorting.
- Efficient inverted-index storage using barrels.
- Selective barrel loading with an LRU cache.
- Support for adding documents through the API.
- C++ search engine integrated with a Python FastAPI backend.

## Technologies

- **C++11:** indexing, storage and search engine.
- **Python 3.10+:** data downloading, index building and API.
- **FastAPI:** backend service.
- **React / Node.js:** frontend.
- **GCC / Microsoft Visual C++:** C++ compilation.

## Run the Application

### Requirements

- C++11 compiler (`g++`)
- Python 3.10+
- Node.js 18+ (frontend only)

Run the following commands from the repository root.

### 1. Install dependencies

```bash
pip install -r requirements.txt
```

### 2. Download the Federal Register corpus

```bash
python scripts/download_fr.py --start 2023-01-01 --end 2025-12-31 --limit 60000 --contact you@example.com
```

This downloads the documents into `data/docs.jsonl`. The download is resumable, so the command can be run again if interrupted.

### 3. Build the full index

```bash
python scripts/build_index.py
```

This compiles the C++ tools, validates the corpus and builds the index in `data/full_index/`. The full application requires at least 45,000 documents.

To enable semantic search, build the semantic index:

```bash
python scripts/build_semantic.py --download --index data/full_index
```

If the GloVe model is unavailable, the semantic step is skipped until it is downloaded.

### 4. Build the frontend

```bash
cd frontend
npm install
npm run build
cd ..
```

### 5. Start the application

```bash
python -m uvicorn api.api:app --port 8000
```

The application is available at:

```text
http://localhost:8000
```

For frontend development:

```bash
cd frontend
npm run dev
```

The development frontend runs at `http://localhost:5173` and communicates with the API on port 8000.

### Environment Variables

| Variable | Default | Description |
|---|---|---|
| `VERIDEX_DATA` | `data/full_index` | Index directory |
| `VERIDEX_MIN_DOCS` | `45000` | Minimum documents for a full index |
| `VERIDEX_ALLOW_SMALL` | Unset | Allows smaller development indexes |
| `VERIDEX_CACHE_MB` | Engine default | Barrel cache budget |
| `VERIDEX_THREADS` | Engine default | Search worker threads |
| `VERIDEX_CORS_ORIGINS` | Vite dev origins | Allowed CORS origins |
| `VERIDEX_FRONTEND` | `frontend/dist` | Frontend build directory |

For development with a smaller index:

```bash
VERIDEX_ALLOW_SMALL=1 VERIDEX_DATA=<index_directory> python -m uvicorn api.api:app --port 8000
```

The application does not automatically fall back to the 500-document sample.

## API

| Endpoint | Description |
|---|---|
| `GET /health` | Health check |
| `GET /stats` | Index statistics |
| `GET /facets` | Available filters |
| `GET /autocomplete?q=` | Search suggestions |
| `GET /search?q=` | Keyword search |
| `GET /semantic` | Semantic search |
| `GET /browse` | Browse documents |
| `POST /documents` | Add a document |
| `POST /documents/text` | Add plain-text documents |
| `POST /documents/upload` | Upload JSON or JSONL documents |

Interactive API documentation is available at `/docs`.

## Search Behaviour

- Keyword search uses AND matching, meaning all query words must be present.
- Results are ranked using BM25, title and abstract weighting, word proximity and small document-type and recency bonuses.
- Agency, document type and date filters are applied as hard filters.
- Semantic search expands query words using precomputed GloVe neighbours.
- Autocomplete uses a trie ranked by document frequency.
- Added documents are saved in `added_docs.jsonl` and replayed when the application starts.

No external API or LLM is used for search.

## Components

| Component | Source | Purpose | Output |
|---|---|---|---|
| Downloader | `scripts/download_fr.py` | Downloads Federal Register documents | `data/docs.jsonl` |
| Lexicon | `engine/lexicon.cpp` | Maps words to wordIDs | `lexicon.txt` |
| Forward Index | `engine/forward_index.cpp` | Maps documents to words and frequencies | `forward_index.bin` |
| Inverted Index | `engine/inverted_index.cpp` | Maps words to document postings and positions | `inverted_index.bin` |
| Barrel Storage | `engine/barrel_storage.cpp` | Saves, loads and validates barrel files | Barrel files and manifest |
| Barrel Builder | `engine/barrel_builder.cpp` | Splits the inverted index into barrels | `barrel_NNNN.bin` |
| Barrel Manager | `engine/barrel_manager.cpp` | Loads required barrels using an LRU cache | Posting lists |
| Memory-mapped Reader | `engine/mapped_index.cpp` | Provides memory-mapped barrel access | Posting views |
| Ranker | `engine/ranker.cpp` | Performs search and ranking | Ranked results |
| Search Server | `engine/main_engine.cpp` | Runs the C++ search process | `engine/search_engine` |

## Individual Component Build and Run Commands

The following examples use the included 500-document sample dataset:

```text
sample/sample_500.jsonl
```

Run commands from the repository root.

### 1. Lexicon

Maps each unique word to a wordID.

**GCC:**

```bash
g++ -std=c++11 -O2 engine/main_lexicon.cpp engine/lexicon.cpp -o engine/lexicon.exe
./engine/lexicon.exe sample/sample_500.jsonl lexicon.txt
```

Output: `lexicon.txt`

### 2. Forward Index

Maps each document to its words and their term frequencies.

**GCC:**

```bash
g++ -std=c++11 -O2 engine/main_forward.cpp engine/forward_index.cpp engine/lexicon.cpp -o engine/forward_index.exe
./engine/forward_index.exe sample/sample_500.jsonl lexicon.txt forward_index.bin
```

Output: `forward_index.bin`

### 3. Inverted Index

Maps each word to the documents containing it, including term frequencies and word positions.

The lexicon and forward index must be generated first from the same dataset.

**GCC:**

```bash
g++ -std=c++11 -O2 engine/main_inverted.cpp engine/inverted_index.cpp engine/forward_index.cpp engine/lexicon.cpp -o engine/inverted_index.exe
./engine/inverted_index.exe forward_index.bin lexicon.txt sample/sample_500.jsonl inverted_index.bin
```

**Visual Studio (MSVC):**

```powershell
cl /EHsc /O2 /std:c++14 engine\main_inverted.cpp engine\inverted_index.cpp engine\forward_index.cpp engine\lexicon.cpp /Fe:engine\inverted_index.exe
.\engine\inverted_index.exe forward_index.bin lexicon.txt sample\sample_500.jsonl inverted_index.bin
```

Output: `inverted_index.bin`

### 4. Inverted Index Testing

**GCC:**

```bash
g++ -std=c++11 -O2 -Iengine tests/test_inverted_index.cpp engine/inverted_index.cpp engine/forward_index.cpp engine/lexicon.cpp -o engine/test_inverted.exe
./engine/test_inverted.exe forward_index.bin lexicon.txt sample/sample_500.jsonl inverted_index.bin
```

**Visual Studio (MSVC):**

```powershell
cl /EHsc /O2 /std:c++14 /Iengine tests\test_inverted_index.cpp engine\inverted_index.cpp engine\forward_index.cpp engine\lexicon.cpp /Fe:engine\test_inverted.exe
.\engine\test_inverted.exe forward_index.bin lexicon.txt sample\sample_500.jsonl inverted_index.bin
```

### 5. Barrel Storage

Handles saving, loading and validating barrel files and the manifest.

**GCC tests:**

```bash
g++ -std=c++11 -O2 -Iengine tests/test_barrel_storage.cpp engine/barrel_storage.cpp -o engine/test_barrel_storage.exe
./engine/test_barrel_storage.exe

g++ -std=c++11 -O2 -Iengine tests/test_barrel_load.cpp engine/barrel_storage.cpp -o engine/test_barrel_load.exe
./engine/test_barrel_load.exe

g++ -std=c++11 -O2 -Iengine tests/test_barrel_corruption.cpp engine/barrel_storage.cpp -o engine/test_barrel_corruption.exe
./engine/test_barrel_corruption.exe
```

Generate the synthetic sample barrels:

```bash
g++ -std=c++11 -O2 -Iengine tests/make_sample_barrels.cpp engine/barrel_storage.cpp -o engine/make_sample_barrels.exe
./engine/make_sample_barrels.exe sample/sample_barrels
```

### 6. Barrel Builder

Splits the inverted index into smaller barrel files based on a target size.

The inverted index must be generated first.

**GCC:**

```bash
g++ -std=c++11 -O2 -Iengine engine/main_barrels.cpp engine/barrel_builder.cpp engine/barrel_storage.cpp engine/inverted_index.cpp engine/forward_index.cpp engine/lexicon.cpp -o engine/build_barrels.exe -lpsapi

./engine/build_barrels.exe inverted_index.bin barrels 32
```

On Linux and macOS, omit `-lpsapi`.

**Visual Studio (MSVC):**

```powershell
cl /EHsc /O2 /std:c++14 /Iengine engine\main_barrels.cpp engine\barrel_builder.cpp engine\barrel_storage.cpp engine\inverted_index.cpp engine\forward_index.cpp engine\lexicon.cpp /Fe:engine\build_barrels.exe /link Psapi.lib

.\engine\build_barrels.exe inverted_index.bin barrels 32
```

Arguments:

```text
<inverted_index.bin> <barrel_output_dir> [target_barrel_MB=32]
```

### 7. Barrel Builder Equivalence Testing

Checks that the generated barrels preserve the original inverted-index data.

**GCC:**

```bash
g++ -std=c++11 -O2 -Iengine tests/test_barrel_equivalence.cpp engine/barrel_storage.cpp engine/inverted_index.cpp engine/forward_index.cpp engine/lexicon.cpp -o engine/test_barrel_equivalence.exe

./engine/test_barrel_equivalence.exe inverted_index.bin barrels
```

**Visual Studio (MSVC):**

```powershell
cl /EHsc /O2 /std:c++14 /Iengine tests\test_barrel_equivalence.cpp engine\barrel_storage.cpp engine\inverted_index.cpp engine\forward_index.cpp engine\lexicon.cpp /Fe:engine\test_barrel_equivalence.exe

.\engine\test_barrel_equivalence.exe inverted_index.bin barrels
```

### 8. Barrel Manager

Loads only the barrels required by a search query and manages them using an LRU cache.

**GCC tests:**

```bash
g++ -std=c++11 -O2 -Iengine tests/test_barrel_manager.cpp engine/barrel_manager.cpp engine/barrel_storage.cpp engine/inverted_index.cpp engine/forward_index.cpp engine/lexicon.cpp -o engine/test_barrel_manager.exe
```

**GCC search demonstration (MinGW on Windows):**

```bash
g++ -std=c++11 -O2 -Iengine engine/main_search.cpp engine/barrel_manager.cpp engine/barrel_storage.cpp engine/lexicon.cpp -o engine/search.exe -lpsapi
```

On Linux, omit `-lpsapi`.

**Visual Studio (MSVC):**

```powershell
cl /EHsc /O2 /std:c++14 /Iengine tests\test_barrel_manager.cpp engine\barrel_manager.cpp engine\barrel_storage.cpp engine\inverted_index.cpp engine\forward_index.cpp engine\lexicon.cpp /Fe:engine\test_barrel_manager.exe

cl /EHsc /O2 /std:c++14 /Iengine engine\main_search.cpp engine\barrel_manager.cpp engine\barrel_storage.cpp engine\lexicon.cpp /Fe:engine\search.exe
```

Generate smaller barrels for selective-loading tests:

```bash
./engine/build_barrels.exe inverted_index.bin barrels_small 0.5
./engine/test_barrel_equivalence.exe inverted_index.bin barrels_small
```

Run the search demonstration:

```bash
./engine/search.exe lexicon.txt barrels_small 4
```

PowerShell:

```powershell
.\engine\search.exe lexicon.txt barrels_small 4
```

The final argument specifies the decoded-cache budget in MiB.

Example queries:

```text
federal
federal regulation
federal regulation
federal government environmental protection agency
```

Use `:quit` to exit.

Run synthetic tests:

```bash
./engine/test_barrel_manager.exe sample/sample_barrels
```

Run real-index equivalence tests:

```bash
./engine/test_barrel_manager.exe barrels_small inverted_index.bin
```

PowerShell:

```powershell
.\engine\test_barrel_manager.exe barrels_small inverted_index.bin
```

### Missing Barrel Test

The following test checks how the manager handles a missing barrel.

**Bash:**

```bash
cp -r sample/sample_barrels barrels_broken
rm barrels_broken/barrel_0000.bin
./engine/test_barrel_manager.exe barrels_broken --expect-load-error
```

**PowerShell:**

```powershell
Copy-Item -Recurse sample\sample_barrels barrels_broken
Remove-Item barrels_broken\barrel_0000.bin
.\engine\test_barrel_manager.exe barrels_broken --expect-load-error
```

Use a fresh `barrels_broken` directory. Do not modify the original sample files.

## Testing

Run the complete project test suite:

```bash
bash tests/run_all.sh
```

This builds a small development index and runs the C++ and engine-protocol tests (17 suites).

The tests cover indexing, barrel storage, corruption handling, selective loading, caching and search correctness.

## Performance and Verification

### 500-document sample

The Barrel Manager was tested using the included 500-document sample.

| Measurement | Two-word query | Repeated query | Five-word query |
|---|---:|---:|---:|
| Matching documents | 89 | 89 | 21 |
| Query time | 3.470 ms | 0.074 ms | 7.719 ms |
| Barrels loaded | 1 | 0 | 3 |
| Cache hits | 1 | 2 | 2 |
| Cache misses | 1 | 0 | 3 |
| Peak process memory | 8.29 MiB | 8.29 MiB | 9.48 MiB |

Repeated queries demonstrate cache reuse and avoid additional barrel-file reads.

### Full-scale verification

The full Federal Register corpus contained 48,266 valid unique documents.

| Measurement | Result |
|---|---:|
| Documents | 48,266 |
| Unique indexed words | 376,052 |
| Postings | 22,719,435 |
| Word positions | 137,899,115 |
| Barrels | 31 |
| Equivalence checks passed | 184,466,147 |
| Failed checks | 0 |

The full-scale equivalence test compared the barrel data with the original inverted index.

To reproduce the full-scale checks after building the indexes:

**Bash:**

```bash
./engine/test_barrel_manager.exe data/full_index/barrels data/full_index/inverted_index.bin
./engine/search.exe data/full_index/lexicon.txt data/full_index/barrels 256
```

**PowerShell:**

```powershell
.\engine\test_barrel_manager.exe data\full_index\barrels data\full_index\inverted_index.bin
.\engine\search.exe data\full_index\lexicon.txt data\full_index\barrels 256
```

Full-corpus files are local artifacts; the repository includes the smaller reproducible sample.

## Deployment

Veridex is deployed on **Oracle Cloud Infrastructure (OCI)**.

**Live application:** [http://152.67.190.238/](http://152.67.190.238/)

The application is served through the API backend and uses the compiled C++ search engine and generated index.

## Known Limitations

- The memory-mapped reader uses POSIX `mmap`; the plain-read fallback for other platforms is not fully tested.
- Semantic expansion does not cover every rare or very common word.
- Documents added through the application are saved separately and are not merged into the existing barrels.
- Full-scale C++ search benchmarks are available, but comprehensive end-to-end application benchmarking remains pending.
- Concurrent query processing and further ranking improvements remain areas for development.

## Data Source

The indexed corpus is sourced from:

- [FederalRegister.gov API](https://www.federalregister.gov/developers/documentation/api/v1)
- GovInfo bulk XML

The project is an independent search application and is not an official Federal Register or GovInfo service.
