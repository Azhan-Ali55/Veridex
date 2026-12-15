"""
Tests the engine process through its JSON-lines protocol (what api/api.py uses):
concurrency, every command, validation errors, adding a document, persistence after restart.

    python tests/test_engine_process.py <index_dir>

The index folder is copied to a temp folder first, so added documents never touch it.
"""
import json, os, shutil, subprocess, sys, tempfile, threading, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.path.join(ROOT, "build", "search_engine" + (".exe" if os.name == "nt" else ""))
failures = checks = 0


def check(cond, what):
    global failures, checks
    checks += 1
    if not cond:
        failures += 1
        print("FAIL:", what)


class Engine:
    def __init__(self, folder):
        self.p = subprocess.Popen([EXE, folder, "--threads", "3"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        self.ready = json.loads(self.p.stdout.readline())
        self.pending, self.lock, self.next = {}, threading.Lock(), 0
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        for line in self.p.stdout:
            r = json.loads(line)
            with self.lock:
                ev = self.pending.pop(r.get("id"), None)
            if ev:
                ev[1].append(r)
                ev[0].set()

    def ask(self, req, timeout=30):
        with self.lock:
            self.next += 1
            rid = self.next
            ev = (threading.Event(), [])
            self.pending[rid] = ev
        self.p.stdin.write(json.dumps(dict(req, id=rid)) + "\n")
        self.p.stdin.flush()
        assert ev[0].wait(timeout), "engine did not answer: %s" % req
        return ev[1][0]

    def close(self):
        self.p.stdin.write(json.dumps({"cmd": "quit"}) + "\n")
        self.p.stdin.flush()
        self.p.wait(timeout=20)


def main():
    src = sys.argv[1]
    tmp = tempfile.mkdtemp(prefix="veridex_test_")
    folder = os.path.join(tmp, "index")
    shutil.copytree(src, folder)
    try:
        e = Engine(folder)
        check(e.ready.get("ready") and e.ready["documents"] > 0, "engine reports ready")
        docs = e.ready["documents"]
        check(e.ask({"cmd": "ping"}).get("ok"), "ping")

        # --- keyword search: AND, paging, fields
        r = e.ask({"cmd": "search", "q": "federal register", "limit": 5})
        check("error" not in r and r["total"] > 0 and len(r["results"]) == min(5, r["total"]), "search returns results")
        top = r["results"][0]
        for k in ("docID", "score", "title", "abstract", "snippet", "url", "date", "dateText", "type", "agencies", "documentNumber"):
            check(k in top, "result has field " + k)
        check(all(x["score"] >= y["score"] for x, y in zip(r["results"], r["results"][1:])), "scores are sorted")
        r2 = e.ask({"cmd": "search", "q": "federal register", "limit": 5, "offset": 5})
        check(not set(x["docID"] for x in r["results"]) & set(x["docID"] for x in r2["results"]), "pages do not overlap")
        r1 = e.ask({"cmd": "search", "q": "federal"})
        r3 = e.ask({"cmd": "search", "q": "federal regulation government"})
        check(r3["total"] <= r1["total"], "adding words never adds results (AND)")
        check(e.ask({"cmd": "search", "q": "FEDERAL   Register!!"})["total"] == r["total"], "case and punctuation are normalised")
        m = e.ask({"cmd": "search", "q": "federal qqqzzzunknownword"})
        check(m["total"] == 0 and m["missing"] == ["qqqzzzunknownword"], "unknown word -> no results, reported as missing")

        # --- validation errors
        for bad in ({"cmd": "search", "q": "!!!"}, {"cmd": "search", "q": "a b", "limit": 0}, {"cmd": "search", "q": "x", "limit": 101},
                    {"cmd": "search", "q": "federal", "offset": 990, "limit": 20}, {"cmd": "search", "q": "federal", "type": "Memo"},
                    {"cmd": "search", "q": "federal", "date_from": "2024/01/01"}, {"cmd": "nonsense"}):
            check("error" in e.ask(bad), "rejects %s" % bad)

        # --- filters
        f = e.ask({"cmd": "search", "q": "federal", "type": "Notice", "limit": 50})
        check(f["total"] > 0 and all(x["type"] == "Notice" for x in f["results"]), "type filter")
        agency = top["agencies"][0] if top["agencies"] else None
        if agency:
            f = e.ask({"cmd": "search", "q": "federal register", "agency": agency.lower(), "limit": 50})
            check(f["total"] > 0 and all(any(agency.lower() in a.lower() for a in x["agencies"]) for x in f["results"]), "agency filter")
        f = e.ask({"cmd": "search", "q": "federal", "date_from": "2024-02-01", "date_to": "2024-02-29", "limit": 50})
        check(all("2024-02-01" <= x["dateText"] <= "2024-02-29" for x in f["results"]), "date filter")

        # --- semantic, autocomplete, browse, facets, stats
        s = e.ask({"cmd": "semantic", "q": "pollution rules"})
        if e.ready.get("semantic"):
            check("error" not in s and "expansions" in s and s["mode"] == "semantic", "semantic search")
        a = e.ask({"cmd": "autocomplete", "q": "fed"})
        check(3 <= len(a["suggestions"]) <= 5 and all(x.startswith("fed") for x in a["suggestions"]), "autocomplete 3-5 suggestions")
        check(e.ask({"cmd": "autocomplete", "q": "FEDERAL reg"})["suggestions"][0].startswith("federal reg"), "autocomplete keeps earlier words, is case-insensitive")
        check(e.ask({"cmd": "autocomplete", "q": "qqqq"})["suggestions"] == [], "autocomplete: no match")
        b = e.ask({"cmd": "browse", "limit": 10})
        check(b["total"] == docs and len(b["results"]) == 10, "browse lists the whole archive")
        check(all(x["dateText"] >= y["dateText"] for x, y in zip(b["results"], b["results"][1:])), "browse is newest first")
        fa = e.ask({"cmd": "facets"})
        check(sum(t["count"] for t in fa["types"]) == docs and fa["agencies"] and fa["dateMin"] <= fa["dateMax"], "facets")
        st = e.ask({"cmd": "stats"})
        check(st["documents"] == docs and st["words"] > 0 and st["threads"] == 3, "stats")

        # --- concurrency: many searches in flight, plus adds, all answered correctly
        queries = ["federal", "federal register", "government regulation", "energy", "public comment notice", "environmental protection agency"]
        expected = {q: e.ask({"cmd": "search", "q": q})["total"] for q in queries}
        results, errors = [], []

        def worker(i):
            for k in range(30):
                q = queries[(i + k) % len(queries)]
                r = e.ask({"cmd": "search", "q": q})
                results.append((q, r.get("total")))
                if "error" in r:
                    errors.append(r)

        threads = [threading.Thread(target=worker, args=(i,)) for i in range(6)]
        t0 = time.time()
        for t in threads: t.start()
        for k in range(3):
            check(e.ask({"cmd": "add", "doc": {"title": "Concurrent addition %d" % k, "body": "regulation concurrent%d" % k}}).get("added"), "add during searches")
        for t in threads: t.join()
        check(not errors and len(results) == 180, "180 concurrent searches answered without errors")
        # 'regulation' queries may grow by the added documents; the others must not change
        check(all(tot == expected[q] for q, tot in results if q in ("federal", "energy", "federal register")), "concurrent results are stable")
        print("180 concurrent searches + 3 adds in %.2f s" % (time.time() - t0))

        # --- adding documents
        bad = e.ask({"cmd": "add", "doc": {"title": "   "}})
        check("error" in bad, "empty title rejected")
        check("error" in e.ask({"cmd": "add", "doc": {"title": "x", "date": "yesterday"}}), "bad date rejected")
        check("error" in e.ask({"cmd": "add", "doc": {"title": "x", "type": "Memo"}}), "bad type rejected")
        t0 = time.time()
        added = e.ask({"cmd": "add", "doc": {"title": "Zebracorn quarterly rule", "abstract": "A zebracorn document", "body": "text about federal zebracorn",
                                            "date": "2026-01-05", "type": "Rule", "agencies": ["Test Agency"], "url": "https://example.test/z"}})
        check(added.get("added") and added["docID"] >= docs, "document added")
        check(time.time() - t0 < 60 and added["ms"] < 60000, "indexing well under 1 minute")
        f = e.ask({"cmd": "search", "q": "zebracorn federal"})
        check(f["total"] == 1 and f["results"][0]["added"] and f["results"][0]["url"] == "https://example.test/z", "added document is searchable")
        check(e.ask({"cmd": "search", "q": "zebracorn", "agency": "test agency", "type": "Rule"})["total"] == 1, "filters apply to added documents")
        check(e.ask({"cmd": "autocomplete", "q": "zebrac"})["suggestions"] == ["zebracorn"], "autocomplete learns new words")
        check(e.ask({"cmd": "stats"})["addedDocuments"] == 4, "stats count added documents")
        e.close()

        # --- persistence: restart and find the added documents again
        e = Engine(folder)
        check(e.ready["added"] == 4 and e.ready["documents"] == docs, "added documents reloaded after restart")
        check(e.ask({"cmd": "search", "q": "zebracorn federal"})["total"] == 1, "added document survives restart")
        e.close()
        # the original index folder was never modified
        check(not os.path.exists(os.path.join(src, "added_docs.jsonl")), "source index untouched")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print("%s: %d checks, %d failed" % ("FAILED" if failures else "PASS", checks, failures))
    sys.exit(1 if failures else 0)


main()
