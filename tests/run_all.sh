#!/usr/bin/env bash
# Compiles and runs every test, from the repo root:   bash tests/run_all.sh
# Uses the 500-document sample only for these functional tests (never for benchmarks).
# Needs g++ (C++17) and python3. Output and binaries go to build/tests/.
set -u
cd "$(dirname "$0")/.."
CXX=${CXX:-g++}; F="-std=c++17 -O2 -pthread -Iengine"
T=build/tests; IDX=build/test_index; E=engine
mkdir -p "$T"
pass=0; fail=0
ok()  { echo "  PASS  $1"; pass=$((pass+1)); }
bad() { echo "  FAIL  $1  (see $T/$1.log)"; fail=$((fail+1)); }
t() { # name, sources..., then "--" and the arguments
  local name=$1; shift; local src=(); while [ "$1" != "--" ]; do src+=("$1"); shift; done; shift
  if ! $CXX $F "${src[@]}" -o "$T/$name" > "$T/$name.log" 2>&1; then bad "$name"; return; fi
  if "$T/$name" "$@" >> "$T/$name.log" 2>&1; then ok "$name"; else bad "$name"; fi
}

echo "== building the sample index (keeps inverted_index.bin for the equivalence tests)"
python3 scripts/build_index.py --docs sample/sample_500.jsonl --out $IDX --allow-small --keep-inverted --force > "$T/build_index.log" 2>&1 \
  && ok build_index || { bad build_index; cat "$T/build_index.log" | tail; exit 1; }
rm -rf $T/barrels_small; mkdir -p $T/barrels_small
build/barrels $IDX/inverted_index.bin $T/barrels_small 0.5 > "$T/barrels_small.log" 2>&1 && ok barrels_small || bad barrels_small

echo "== component tests"
t test_lexicon        tests/test_lexicon.cpp $E/lexicon.cpp --
t test_lexicon_build  tests/test_lexicon_build.cpp $E/lexicon.cpp -- sample/sample_500.jsonl $T/lexicon_check.txt
t test_forward_index  tests/test_forward_index.cpp $E/forward_index.cpp $E/lexicon.cpp --
t test_inverted_index tests/test_inverted_index.cpp $E/inverted_index.cpp $E/forward_index.cpp $E/lexicon.cpp -- $IDX/forward_index.bin $IDX/lexicon.txt sample/sample_500.jsonl $IDX/inverted_index.bin
t test_barrel_storage tests/test_barrel_storage.cpp $E/barrel_storage.cpp --
t test_barrel_load    tests/test_barrel_load.cpp $E/barrel_storage.cpp --
t test_barrel_corruption tests/test_barrel_corruption.cpp $E/barrel_storage.cpp --
t test_barrel_equivalence tests/test_barrel_equivalence.cpp $E/barrel_storage.cpp $E/inverted_index.cpp $E/forward_index.cpp $E/lexicon.cpp -- $IDX/inverted_index.bin $T/barrels_small
BM="tests/test_barrel_manager.cpp $E/barrel_manager.cpp $E/barrel_storage.cpp $E/inverted_index.cpp $E/forward_index.cpp $E/lexicon.cpp"
t test_barrel_manager $BM -- sample/sample_barrels
t test_barrel_manager_real $BM -- $T/barrels_small $IDX/inverted_index.bin
rm -rf $T/barrels_broken; cp -r sample/sample_barrels $T/barrels_broken; rm $T/barrels_broken/barrel_0000.bin
t test_barrel_missing $BM -- $T/barrels_broken --expect-load-error
t test_doc_store      tests/test_doc_store.cpp $E/doc_store.cpp $E/lexicon.cpp --

echo "== search engine tests"
SE="$E/ranker.cpp $E/mapped_index.cpp $E/barrel_manager.cpp $E/barrel_storage.cpp $E/lexicon.cpp $E/trie.cpp $E/forward_index.cpp $E/doc_store.cpp $E/doc_meta.cpp"
t test_ranker tests/test_ranker.cpp $SE -- $IDX federal government regulation
t test_search tests/test_search.cpp $SE -- $IDX sample/sample_500.jsonl

echo "== engine process, API-level protocol tests"
if python3 tests/test_engine_process.py $IDX > "$T/test_engine_process.log" 2>&1; then ok test_engine_process; else bad test_engine_process; fi

echo; echo "passed: $pass   failed: $fail"
[ "$fail" -eq 0 ]
