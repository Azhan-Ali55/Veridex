import re
import numpy as np
import json
import os
import queue
import subprocess
import threading
from contextlib import asynccontextmanager
from pathlib import Path

from fastapi import FastAPI, HTTPException, Query
from fastapi.middleware.cors import CORSMiddleware

ROOT = Path(__file__).resolve().parent.parent
ENGINE_EXE = ROOT / "engine" / ("search_engine.exe" if os.name == "nt" else "search_engine")
# Index folder; set VERIDEX_DATA to use the full dataset later
DATA_DIR = os.environ.get("VERIDEX_DATA", "data/sample_index")


class Engine:
    """One long-running C++ process: a JSON line in, a JSON line out."""

    def __init__(self):
        self.lock = threading.Lock()  # the engine handles one request at a time
        self.process = None
        self.lines = None

    def start(self):
        if not ENGINE_EXE.exists():
            raise RuntimeError(f"Engine not found: {ENGINE_EXE}")
        self.process = subprocess.Popen(
            [str(ENGINE_EXE), DATA_DIR], cwd=str(ROOT),
            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            text=True, encoding="utf-8", errors="replace")
        # A reader thread lets us apply timeouts (also works on Windows)
        self.lines = queue.Queue()
        threading.Thread(target=self._read, args=(self.process.stdout, self.lines),
                         daemon=True).start()
        ready = self._next(600)  # first line arrives once the indexes are loaded
        if not ready.get("ready"):
            raise RuntimeError(ready.get("error", "Engine failed to start"))

    @staticmethod
    def _read(pipe, lines):
        for line in pipe:
            lines.put(line)
        lines.put(None)  # marks that the engine has exited

    def _next(self, timeout):
        line = self.lines.get(timeout=timeout)
        if line is None:
            raise RuntimeError("Engine stopped unexpectedly")
        return json.loads(line)

    def ask(self, request, timeout=30):
        with self.lock:
            try:
                # Restart automatically if the engine has died
                if self.process is None or self.process.poll() is not None:
                    self.start()
                self.process.stdin.write(json.dumps(request) + "\n")
                self.process.stdin.flush()
                reply = self._next(timeout)
            except queue.Empty:
                self.stop()  # a late reply must not answer the next request
                raise HTTPException(504, "Engine timed out")
            except (OSError, RuntimeError, ValueError) as error:
                self.stop()
                raise HTTPException(500, f"Engine error: {error}")
        if "error" in reply:
            raise HTTPException(500, reply["error"])
        return reply

    def stop(self):
        if self.process is not None:
            self.process.kill()
            self.process.wait()
            self.process = None


engine = Engine()


@asynccontextmanager
async def lifespan(app):
    engine.start()  # load everything when the server starts
    yield
    engine.stop()   # close the engine when the server stops


app = FastAPI(title="Veridex Search API", lifespan=lifespan)
app.add_middleware(CORSMiddleware, allow_origins=["*"],
                   allow_methods=["*"], allow_headers=["*"])


@app.get("/")
def home():
    return {"message": "Veridex Search API is running"}


@app.get("/search")
def search(q: str = Query(..., min_length=1), agency: str = "",
           limit: int = Query(20, ge=1, le=100)):
    return engine.ask({"cmd": "search", "q": q, "agency": agency, "limit": limit})


@app.get("/autocomplete")
def autocomplete(q: str = Query(..., min_length=1)):
    return engine.ask({"cmd": "autocomplete", "q": q}, timeout=10)
import datetime as dt
from typing import List, Optional

from fastapi import Request
from fastapi.concurrency import run_in_threadpool
from pydantic import BaseModel, Field


class NewDocument(BaseModel):
    title: str = Field(..., min_length=1)
    abstract: str = ""
    body: str = ""
    url: str = ""
    date: Optional[dt.date] = None  # defaults to today
    type: str = "Other"
    agencies: List[str] = []


# JSON documents (also what a UI form would send)
@app.post("/documents")
def add_document(doc: NewDocument):
    data = doc.model_dump()
    data["date"] = int((doc.date or dt.date.today()).strftime("%Y%m%d"))
    return engine.ask({"cmd": "add", "doc": data})


# Plain text: the first line is the title, the rest is the body
@app.post("/documents/text")
async def add_text_document(request: Request):
    text = (await request.body()).decode("utf-8-sig", errors="replace").strip()
    if not text:
        raise HTTPException(400, "The document is empty")
    title, _, body = text.partition("\n")
    return await run_in_threadpool(
        add_document, NewDocument(title=title.strip(), body=body.strip()))
    
import numpy as np

# Word vectors for semantic search (optional: the API still runs without the file)
try:
    _glove = np.load(ROOT / "data" / "glove_small.npz")
    GLOVE_WORDS = [str(w) for w in _glove["words"]]
    GLOVE_VECS = _glove["vectors"]                      # unit length: dot product = cosine similarity
    GLOVE_INDEX = {w: i for i, w in enumerate(GLOVE_WORDS)}
except Exception:
    GLOVE_WORDS, GLOVE_VECS, GLOVE_INDEX = [], None, {}


@app.get("/semantic")
def semantic(q: str = Query(..., min_length=1), agency: str = "",
             limit: int = Query(20, ge=1, le=100)):
    if GLOVE_VECS is None:
        raise HTTPException(503, "Word vectors not loaded (data/glove_small.npz)")

    # 1. Find words close in meaning to each query word
    words = re.findall(r"[a-z0-9]+", q.lower())
    extra = []
    for w in words:
        i = GLOVE_INDEX.get(w)
        if i is None:
            continue
        sims = GLOVE_VECS @ GLOVE_VECS[i]               # similarity to all 80,000 words
        for j in np.argsort(-sims)[1:4]:                # top 3, skipping the word itself
            near = GLOVE_WORDS[j]
            if sims[j] >= 0.6 and near not in words and near not in extra:
                extra.append(near)

    # 2. Search the original query normally (up to 100 results, merged below)
    base = engine.ask({"cmd": "search", "q": q, "agency": agency, "limit": 100})
    merged = {r["docID"]: r for r in base["results"]}

    # 3. Search the related words; their scores count 40% as much as the original query's
    if extra:
        more = engine.ask({"cmd": "search", "q": " ".join(extra),
                           "agency": agency, "limit": 100})
        for r in more["results"]:
            if r["docID"] in merged:
                merged[r["docID"]]["score"] += 0.4 * r["score"]
            else:
                r["score"] *= 0.4
                merged[r["docID"]] = r

    ranked = sorted(merged.values(), key=lambda r: -r["score"])
    return {"query": q, "expandedWith": extra, "total": len(ranked),
            "results": ranked[:limit]}