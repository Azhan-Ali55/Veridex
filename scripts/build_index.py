"""
build_index.py -- validate the corpus and build every index the engine needs.

    python scripts/build_index.py                      # data/docs.jsonl -> data/full_index
    python scripts/build_index.py --force              # rebuild everything
    python scripts/build_index.py --docs sample/sample_500.jsonl --out /tmp/dev_index --allow-small   # dev only

Steps (each one is skipped when it already finished for this exact corpus, so an
interrupted build resumes where it stopped):
    validate   count valid documents, duplicates, median length, metadata completeness
    compile    build the C++ tools and the engine
    lexicon -> forward index -> inverted index -> barrels      (the chain)
    docstore                                                   (runs in parallel with the chain)
    metadata   ranking metadata table (engine --prepare)
    semantic   precomputed GloVe neighbours (only if a GloVe file is present)

The corpus must hold at least 45,000 documents unless --allow-small is given.
"""
import argparse, json, os, shutil, statistics, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ENGINE = os.path.join(ROOT, "engine")
BIN = os.path.join(ROOT, "build")
EXE = ".exe" if os.name == "nt" else ""
MIN_DOCS = 45000

TOOLS = {   # name -> source files (relative to engine/)
    "lexicon":  ["main_lexicon.cpp", "lexicon.cpp"],
    "forward":  ["main_forward.cpp", "forward_index.cpp", "lexicon.cpp"],
    "inverted": ["main_inverted.cpp", "inverted_index.cpp", "forward_index.cpp", "lexicon.cpp"],
    "barrels":  ["main_barrels.cpp", "barrel_builder.cpp", "barrel_storage.cpp", "inverted_index.cpp", "forward_index.cpp", "lexicon.cpp"],
    "docstore": ["main_docstore.cpp", "doc_store.cpp", "lexicon.cpp"],
    "search_engine": ["main_engine.cpp", "ranker.cpp", "mapped_index.cpp", "barrel_storage.cpp", "lexicon.cpp",
                      "trie.cpp", "forward_index.cpp", "doc_store.cpp", "doc_meta.cpp"],
}


def log(msg):
    print(msg, flush=True)


def fingerprint(path):
    st = os.stat(path)
    return "%d:%d" % (st.st_size, st.st_mtime_ns)


def validate(docs_path, report_path, fix):
    """One pass over the corpus. Docs are numbered by their position among valid lines, exactly as the C++ code does."""
    n = bad = empty = dup = 0
    seen, lengths, missing = set(), [], {"title": 0, "publication_date": 0, "agency_names": 0, "type": 0, "abstract": 0}
    clean_path = docs_path + ".dedup.tmp"
    out = open(clean_path, "w", encoding="utf-8") if fix else None
    with open(docs_path, encoding="utf-8") as f:
        for line in f:
            if not line.strip():
                continue
            try:
                d = json.loads(line)
                if not isinstance(d, dict):
                    raise ValueError
            except ValueError:
                bad += 1
                continue
            key = d.get("document_number")
            if key is not None and key in seen:
                dup += 1
                continue
            if key is not None:
                seen.add(key)
            text = d.get("text") if isinstance(d.get("text"), str) else ""
            words = len(text.split())
            if words == 0:
                empty += 1
            for field in missing:
                if not d.get(field):
                    missing[field] += 1
            lengths.append(words)
            n += 1
            if out:
                out.write(line if line.endswith("\n") else line + "\n")
    if out:
        out.close()
        if dup or bad:
            os.replace(clean_path, docs_path)
            log("Rewrote %s without %d duplicate and %d malformed lines" % (docs_path, dup, bad))
            bad = dup = 0
        else:
            os.remove(clean_path)
    report = {"documents": n, "malformed_lines": bad, "duplicate_document_numbers": dup, "empty_text": empty,
              "median_words": statistics.median(lengths) if lengths else 0,
              "mean_words": round(sum(lengths) / max(1, len(lengths)), 1),
              "missing_metadata": missing}
    with open(report_path, "w") as f:
        json.dump(report, f, indent=1)
    return report


def newer(binary, sources):
    return os.path.exists(binary) and os.path.getmtime(binary) >= max(os.path.getmtime(s) for s in sources)


def find_compiler():
    """CXX if set; otherwise g++, clang++, or Visual Studio's cl (run from a Developer PowerShell)."""
    cxx = os.environ.get("CXX")
    if cxx:
        return cxx
    for c in ("g++", "clang++", "cl"):
        if shutil.which(c):
            return c
    sys.exit("No C++ compiler found on PATH. Install MSYS2 g++, or open a 'Developer PowerShell for VS' "
             "(Visual Studio with the 'Desktop development with C++' workload), then run this again.")


def compile_command(cxx, files, binary, name):
    srcs = [os.path.join(ENGINE, f) for f in files]
    if os.path.basename(cxx).lower().startswith("cl"):  # MSVC
        obj = os.path.join(BIN, "obj_" + name) + os.sep
        os.makedirs(obj, exist_ok=True)
        return [cxx, "/nologo", "/std:c++17", "/O2", "/EHsc", "/utf-8", "/I", ENGINE, "/Fo" + obj, "/Fe" + binary] + srcs + ["psapi.lib"]
    cmd = [cxx, "-std=c++17", "-O2", "-pthread", "-I", ENGINE] + srcs + ["-o", binary]
    if os.name == "nt":
        cmd.append("-lpsapi")  # process-memory statistics used by barrel_builder.cpp
    return cmd


def compile_tools():
    os.makedirs(BIN, exist_ok=True)
    cxx = find_compiler()
    for name, files in TOOLS.items():
        sources = [os.path.join(ENGINE, f) for f in files] + [os.path.join(ENGINE, h) for h in os.listdir(ENGINE) if h.endswith(".hpp")]
        binary = os.path.join(BIN, name + EXE)
        if newer(binary, sources):
            continue
        log("compiling %s" % name)
        subprocess.run(compile_command(cxx, files, binary, name), check=True)
    # the API starts engine/search_engine
    shutil.copy2(os.path.join(BIN, "search_engine" + EXE), os.path.join(ENGINE, "search_engine" + EXE))


def run(label, cmd, timings):
    t = time.time()
    p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL if label != "metadata" else subprocess.PIPE)
    return p, t, label


def finish(p, t, label, timings):
    p.wait()
    if p.returncode != 0:
        sys.exit("step %s failed (exit %d)" % (label, p.returncode))
    timings[label] = round(time.time() - t, 1)
    log("  %-9s %6.1f s" % (label, timings[label]))


def main():
    wall_start = time.time()
    ap = argparse.ArgumentParser()
    ap.add_argument("--docs", default=os.path.join(ROOT, "data", "docs.jsonl"))
    ap.add_argument("--out", default=os.path.join(ROOT, "data", "full_index"))
    ap.add_argument("--force", action="store_true", help="rebuild every step")
    ap.add_argument("--fix", action="store_true", help="remove duplicate/malformed lines from the corpus file")
    ap.add_argument("--allow-small", action="store_true", help="development only: accept fewer than 45,000 documents")
    ap.add_argument("--barrel-mb", type=float, default=32.0)
    ap.add_argument("--keep-inverted", action="store_true", help="keep inverted_index.bin (about 1 GB) after the barrels are built")
    ap.add_argument("--glove", default=os.path.join(ROOT, "data", "glove", "glove-wiki-gigaword-100.gz"))
    a = ap.parse_args()

    if not os.path.exists(a.docs):
        sys.exit("Corpus not found: %s\nRun: python scripts/download_fr.py --start 2010-01-01 --end 2025-12-31 --limit 60000" % a.docs)
    os.makedirs(a.out, exist_ok=True)
    state_path = os.path.join(a.out, "build_state.json")
    fp = fingerprint(a.docs)
    state = {}
    if os.path.exists(state_path) and not a.force:
        state = json.load(open(state_path))
    if state.get("corpus") != fp:
        state = {"corpus": fp, "done": {}, "seconds": {}}
    done, seconds = state["done"], state["seconds"]

    def save():
        json.dump(state, open(state_path, "w"), indent=1)

    log("== validating %s" % a.docs)
    report = validate(a.docs, os.path.join(a.out, "validation.json"), a.fix)
    fp = fingerprint(a.docs)
    if fp != state["corpus"]:
        state = {"corpus": fp, "done": {}, "seconds": {}}
        done, seconds = state["done"], state["seconds"]
    log(json.dumps(report))
    if report["duplicate_document_numbers"] or report["malformed_lines"]:
        sys.exit("The corpus has duplicate or malformed lines; rerun with --fix to remove them.")
    if report["documents"] < MIN_DOCS and not a.allow_small:
        sys.exit("Only %d valid documents (the project needs %d). The sample corpus must not be used as the final dataset; "
                 "restore the full corpus (scripts/download_fr.py) or pass --allow-small for development." % (report["documents"], MIN_DOCS))
    if report["median_words"] < 100:
        sys.exit("Median document length is %s words; the project needs at least 100." % report["median_words"])
    done.pop("complete", None)
    save()

    compile_tools()
    S = lambda name: os.path.join(a.out, name)
    B = lambda name: os.path.join(BIN, name + EXE)
    timings = {}

    def step(name, cmd, outputs):
        """Runs one step unless its outputs exist and it is marked done. Returns the running process, or None."""
        if not a.force and done.get(name) and all(os.path.exists(o) for o in outputs):
            log("  %-9s already done" % name)
            return None
        done.pop(name, None)
        save()
        return run(name, cmd, timings)

    def mark(name, handle):
        finish(*handle, timings)
        done[name] = True
        seconds[name] = timings[name]
        save()

    log("== building indexes into %s" % a.out)
    # The document store only needs the corpus, so it runs alongside the lexicon/forward/inverted chain.
    store = step("docstore", [B("docstore"), a.docs, S("doc_store_data.jsonl"), S("doc_store_offsets.idx")],
                 [S("doc_store_data.jsonl"), S("doc_store_offsets.idx")])
    for name, cmd, outs in [
        ("lexicon", [B("lexicon"), a.docs, S("lexicon.txt")], [S("lexicon.txt")]),
        ("forward", [B("forward"), a.docs, S("lexicon.txt"), S("forward_index.bin")], [S("forward_index.bin")]),
        ("inverted", [B("inverted"), S("forward_index.bin"), S("lexicon.txt"), a.docs, S("inverted_index.bin")], [S("inverted_index.bin")]),
    ]:
        if name == "inverted" and done.get("barrels") and os.path.exists(S("barrels/manifest.bin")):
            continue  # barrels exist, so the (large) inverted index is no longer needed
        h = step(name, cmd, outs)
        if h:
            mark(name, h)
        if name == "lexicon" and store:   # stagger so the two jobs share the CPU sensibly
            pass
    if not done.get("barrels") or a.force or not os.path.exists(S("barrels/manifest.bin")):
        shutil.rmtree(S("barrels.building"), ignore_errors=True)
        os.makedirs(S("barrels.building"))
        h = step("barrels", [B("barrels"), S("inverted_index.bin"), S("barrels.building"), str(a.barrel_mb)], [])
        if h:
            mark("barrels", h)
            shutil.rmtree(S("barrels"), ignore_errors=True)
            os.replace(S("barrels.building"), S("barrels"))   # the barrel folder appears only when complete
    else:
        log("  barrels   already done")
    if store:
        mark("docstore", store)
    if not a.keep_inverted and os.path.exists(S("inverted_index.bin")):
        os.remove(S("inverted_index.bin"))

    h = step("metadata", [B("search_engine"), a.out, "--prepare"], [S("doc_meta.bin")])
    if h:
        mark("metadata", h)

    if os.path.exists(a.glove):
        sem = step("semantic", [sys.executable, os.path.join(ROOT, "scripts", "build_semantic.py"), "--index", a.out, "--glove", a.glove],
                   [S("semantic_neighbors.tsv")])
        if sem:
            mark("semantic", sem)
    else:
        log("  semantic  SKIPPED: %s not found (python scripts/build_semantic.py --download --index %s)" % (a.glove, a.out))

    size = sum(os.path.getsize(os.path.join(dp, f)) for dp, _, fs in os.walk(a.out) for f in fs)
    info = {"complete": True, "corpus": os.path.abspath(a.docs), "documents": report["documents"], "median_words": report["median_words"],
            "full_dataset": report["documents"] >= MIN_DOCS, "semantic": os.path.exists(S("semantic_neighbors.tsv")),
            "index_bytes": size, "step_seconds": seconds, "built": time.strftime("%Y-%m-%d %H:%M:%S")}
    json.dump(info, open(S("index_info.json"), "w"), indent=1)
    log("== done: %d documents, index folder %.0f MB, wall time %.0f s (steps overlap)" % (report["documents"], size / 1048576, time.time() - wall_start))


if __name__ == "__main__":
    main()
