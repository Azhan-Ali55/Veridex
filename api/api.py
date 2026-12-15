"""
Veridex search API (FastAPI).

Start:   uvicorn api.api:app --host 0.0.0.0 --port 8000        (from the repo root)

The C++ engine (engine/search_engine) runs as ONE long-lived child process. Requests are sent to it
as JSON lines tagged with an id, and replies are matched back by id, so many HTTP requests can be in
flight at once: the engine answers them on its own worker threads and there is no global lock here.

Environment variables
    VERIDEX_DATA          index folder (default: data/full_index). There is NO fallback to the sample index.
    VERIDEX_MIN_DOCS      refuse to serve fewer documents than this (default 45000, the project minimum)
    VERIDEX_ALLOW_SMALL   set to 1 to serve a small index anyway (development only)
    VERIDEX_CACHE_MB      barrel mapping budget for the engine (default 512)
    VERIDEX_THREADS       engine worker threads (default: engine decides, 2-4)
    VERIDEX_CORS_ORIGINS  comma-separated allowed origins (default: the Vite dev server); "*" allows all
    VERIDEX_FRONTEND      folder with the built frontend to serve at / (default: frontend/dist if it exists)
"""
import datetime as dt
import itertools
import json
import os
import subprocess
import threading
import time
from concurrent.futures import Future, TimeoutError as FutureTimeout
from contextlib import asynccontextmanager
from pathlib import Path
from typing import List, Optional

from fastapi import FastAPI, HTTPException, Query, Request
from fastapi.concurrency import run_in_threadpool
from fastapi.middleware.cors import CORSMiddleware
from fastapi.staticfiles import StaticFiles
from pydantic import BaseModel, Field

ROOT = Path(__file__).resolve().parent.parent
ENGINE_EXE = ROOT / "engine" / ("search_engine.exe" if os.name == "nt" else "search_engine")
_data = Path(os.environ.get("VERIDEX_DATA", "data/full_index"))
DATA_DIR = _data if _data.is_absolute() else ROOT / _data
MIN_DOCS = int(os.environ.get("VERIDEX_MIN_DOCS", "45000"))
ALLOW_SMALL = os.environ.get("VERIDEX_ALLOW_SMALL") == "1"
CACHE_MB = os.environ.get("VERIDEX_CACHE_MB", "512")
THREADS = os.environ.get("VERIDEX_THREADS", "")
CORS = [o.strip() for o in os.environ.get("VERIDEX_CORS_ORIGINS", "http://localhost:5173,http://127.0.0.1:5173").split(",") if o.strip()]
MAX_UPLOAD_BYTES = 50 * 1024 * 1024
MAX_UPLOAD_DOCS = 500

REQUIRED_FILES = ["lexicon.txt", "forward_index.bin", "doc_store_data.jsonl", "doc_store_offsets.idx", "barrels/manifest.bin"]


class EngineDown(Exception):
    pass


class Engine:
    """Client for the persistent C++ engine process. Thread-safe; replies are matched to requests by id."""

    def __init__(self):
        self.proc = None
        self.ready = None
        self.pending = {}
        self.ids = itertools.count(1)
        self.pending_lock = threading.Lock()   # guards `pending` (held for dictionary operations only)
        self.write_lock = threading.Lock()     # one request line at a time on stdin (held for microseconds)
        self.start_lock = threading.Lock()     # only one thread (re)starts the process
        self.restarts = 0

    # --- process management
    def start(self):
        with self.start_lock:
            if self.alive():
                return
            if not ENGINE_EXE.exists():
                raise RuntimeError(f"Engine not built: {ENGINE_EXE}. Run: python scripts/build_index.py")
            cmd = [str(ENGINE_EXE), str(DATA_DIR), "--cache-mb", CACHE_MB]
            if THREADS:
                cmd += ["--threads", THREADS]
            self.proc = subprocess.Popen(cmd, cwd=str(ROOT), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                         text=True, encoding="utf-8", errors="replace", bufsize=1)
            first = Future()
            self._first = first
            threading.Thread(target=self._read, args=(self.proc, first), daemon=True).start()
            try:
                reply = first.result(timeout=900)   # the first line arrives once the indexes are open
            except (FutureTimeout, EngineDown) as error:
                self.stop()
                raise RuntimeError(f"Engine did not start: {error}")
            if not reply.get("ready"):
                self.stop()
                raise RuntimeError(reply.get("error", "Engine failed to start"))
            self.ready = reply

    def alive(self):
        return self.proc is not None and self.proc.poll() is None

    def stop(self):
        proc, self.proc = self.proc, None
        if proc is not None:
            try:
                proc.kill()
                proc.wait(timeout=10)
            except Exception:
                pass
        self._fail_all(EngineDown("Engine stopped"))

    def _fail_all(self, error):
        with self.pending_lock:
            waiting, self.pending = self.pending, {}
        for future in waiting.values():
            if not future.done():
                future.set_exception(error)

    def _read(self, proc, first):
        for line in proc.stdout:
            try:
                reply = json.loads(line)
            except ValueError:
                continue
            rid = reply.get("id")
            if rid is None:
                if not first.done():
                    first.set_result(reply)
                continue
            with self.pending_lock:
                future = self.pending.pop(rid, None)
            if future is not None and not future.done():
                future.set_result(reply)
        # stdout closed: the engine has exited
        if not first.done():
            first.set_exception(EngineDown("engine exited during start-up"))
        if self.proc is proc:
            self.proc = None
        self._fail_all(EngineDown("Engine exited unexpectedly"))

    # --- requests
    def ask(self, request, timeout=30.0):
        for attempt in (0, 1):
            if not self.alive():
                self.restarts += 1
                try:
                    self.start()
                except RuntimeError as error:
                    raise HTTPException(503, str(error))
            rid = next(self.ids)
            future = Future()
            with self.pending_lock:
                self.pending[rid] = future
            try:
                with self.write_lock:
                    self.proc.stdin.write(json.dumps(dict(request, id=rid)) + "\n")
                    self.proc.stdin.flush()
                reply = future.result(timeout=timeout)
            except FutureTimeout:
                with self.pending_lock:
                    self.pending.pop(rid, None)    # a late reply is simply ignored: ids make that safe
                raise HTTPException(504, "The search engine timed out")
            except (EngineDown, OSError, ValueError, AttributeError):
                with self.pending_lock:
                    self.pending.pop(rid, None)
                if attempt == 0:
                    continue                       # engine died: restart once and retry
                raise HTTPException(503, "The search engine is unavailable")
            if "error" in reply:
                message = reply["error"]
                if message.startswith(("Ranking failed", "Request failed", "Failed")):
                    raise HTTPException(500, message)
                if message.startswith("Semantic search is not available"):
                    raise HTTPException(503, message)
                raise HTTPException(400, message)
            reply.pop("id", None)
            return reply


engine = Engine()
startup_error = None
index_info = {}


def check_index_folder():
    missing = [name for name in REQUIRED_FILES if not (DATA_DIR / name).exists()]
    if missing:
        return (f"The search index is not available at {DATA_DIR}. Missing: {', '.join(missing)}. "
                "Build it from the full corpus with: python scripts/build_index.py "
                "(the 500-document sample is never used as a fallback).")
    info_path = DATA_DIR / "index_info.json"
    if info_path.exists():
        info = json.loads(info_path.read_text())
        index_info.update(info)
        if not info.get("complete"):
            return f"The index at {DATA_DIR} is incomplete; rerun python scripts/build_index.py"
    return None


@asynccontextmanager
async def lifespan(app):
    global startup_error
    startup_error = check_index_folder()
    if startup_error is None:
        try:
            engine.start()
            if engine.ready["documents"] < MIN_DOCS and not ALLOW_SMALL:
                startup_error = (f"The index holds only {engine.ready['documents']} documents; the full archive has at least "
                                 f"{MIN_DOCS}. Refusing to serve a partial/sample index (set VERIDEX_ALLOW_SMALL=1 for development).")
                engine.stop()
        except RuntimeError as error:
            startup_error = str(error)
    if startup_error:
        print("VERIDEX STARTUP PROBLEM:", startup_error, flush=True)
    yield
    engine.stop()


app = FastAPI(title="Veridex Search API", lifespan=lifespan)
app.add_middleware(CORSMiddleware, allow_origins=CORS, allow_methods=["*"], allow_headers=["*"])


def ask(request, timeout=30.0):
    if startup_error:
        raise HTTPException(503, startup_error)
    return engine.ask(request, timeout)


@app.get("/api")
def home():
    return {"message": "Veridex Search API is running", "ready": startup_error is None}


@app.get("/health")
def health():
    if startup_error:
        raise HTTPException(503, startup_error)
    return {"status": "ok", "documents": engine.ready["documents"], "restarts": engine.restarts}


@app.get("/stats")
def stats():
    reply = ask({"cmd": "stats"})
    reply["fullDataset"] = reply["archiveDocuments"] >= MIN_DOCS
    reply["minDocuments"] = MIN_DOCS
    reply["index"] = index_info
    return reply


DATE = Query(None, pattern=r"^\d{4}-\d{2}-\d{2}$", description="YYYY-MM-DD")


def filters(agency, type, date_from, date_to):
    f = {}
    if agency: f["agency"] = agency
    if type: f["type"] = type
    if date_from: f["date_from"] = date_from
    if date_to: f["date_to"] = date_to
    return f


@app.get("/search")
def search(q: str = Query(..., min_length=1, max_length=500), agency: str = "", type: str = "",
           date_from: Optional[str] = DATE, date_to: Optional[str] = DATE,
           limit: int = Query(20, ge=1, le=100), offset: int = Query(0, ge=0, le=1000)):
    return ask({"cmd": "search", "q": q, "limit": limit, "offset": offset, **filters(agency, type, date_from, date_to)})


@app.get("/semantic")
def semantic(q: str = Query(..., min_length=1, max_length=500), agency: str = "", type: str = "",
             date_from: Optional[str] = DATE, date_to: Optional[str] = DATE,
             limit: int = Query(20, ge=1, le=100), offset: int = Query(0, ge=0, le=1000)):
    return ask({"cmd": "semantic", "q": q, "limit": limit, "offset": offset, **filters(agency, type, date_from, date_to)})


@app.get("/autocomplete")
def autocomplete(q: str = Query(..., min_length=1, max_length=100)):
    return ask({"cmd": "autocomplete", "q": q}, timeout=10)


@app.get("/browse")
def browse(agency: str = "", type: str = "", date_from: Optional[str] = DATE, date_to: Optional[str] = DATE,
           sort: str = Query("date_desc", pattern="^(date_desc|date_asc|agency)$"),
           limit: int = Query(20, ge=1, le=100), offset: int = Query(0, ge=0, le=1000)):
    return ask({"cmd": "browse", "sort": sort, "limit": limit, "offset": offset, **filters(agency, type, date_from, date_to)})


_facets = {"at": 0.0, "value": None, "docs": -1}


@app.get("/facets")
def facets():
    """Agencies, document types and years with counts (cached for 30 s; reset when a document is added)."""
    if _facets["value"] is None or time.time() - _facets["at"] > 30:
        _facets.update(value=ask({"cmd": "facets"}), at=time.time())
    return _facets["value"]


# ---------------------------------------------------------------- adding documents

class NewDocument(BaseModel):
    title: str = Field(..., min_length=1, max_length=1000)
    abstract: str = Field("", max_length=100000)
    body: str = ""
    url: str = ""
    date: Optional[dt.date] = None  # defaults to today
    type: str = "Other"             # Rule, Proposed Rule, Notice, Presidential, Other
    agencies: List[str] = []


def add_to_engine(doc: dict):
    reply = ask({"cmd": "add", "doc": doc}, timeout=120)
    _facets["value"] = None
    return reply


@app.post("/documents")
def add_document(doc: NewDocument):
    data = doc.model_dump(mode="json")
    data["date"] = (doc.date or dt.date.today()).isoformat()
    return add_to_engine(data)


@app.post("/documents/text")
async def add_text_document(request: Request):
    """Plain text: the first line is the title, the rest is the body."""
    raw = await request.body()
    if len(raw) > MAX_UPLOAD_BYTES:
        raise HTTPException(413, "File is larger than 50 MB")
    text = raw.decode("utf-8-sig", errors="replace").strip()
    if not text:
        raise HTTPException(400, "The document is empty")
    title, _, body = text.partition("\n")
    return await run_in_threadpool(add_document, NewDocument(title=title.strip()[:1000], body=body.strip()))


def from_dataset_format(d: dict) -> dict:
    """Accepts our simple schema or the Federal Register dataset schema (as in data/docs.jsonl)."""
    def text(*keys):
        for k in keys:
            if isinstance(d.get(k), str) and d[k]:
                return d[k]
        return ""
    agencies = d.get("agencies") or d.get("agency_names") or []
    date = d.get("date") or d.get("publication_date") or dt.date.today().isoformat()
    if isinstance(date, int):
        date = f"{date // 10000:04d}-{date // 100 % 100:02d}-{date % 100:02d}"
    return {"title": text("title"), "abstract": text("abstract"), "body": text("body", "text"),
            "url": text("url", "html_url"), "date": date, "type": text("type") or "Other",
            "agencies": [a for a in agencies if isinstance(a, str)] if isinstance(agencies, list) else agencies}


@app.post("/documents/upload")
async def upload_documents(request: Request):
    """A JSON file: one document, a list of documents, or JSON Lines. Fields as in the dataset
    (title, abstract, text, html_url, publication_date, agency_names, type) or as in POST /documents."""
    raw = await request.body()
    if len(raw) > MAX_UPLOAD_BYTES:
        raise HTTPException(413, "File is larger than 50 MB")
    text = raw.decode("utf-8-sig", errors="replace").strip()
    if not text:
        raise HTTPException(400, "The file is empty")
    try:
        parsed = json.loads(text)
        items = parsed if isinstance(parsed, list) else [parsed]
    except ValueError:
        items = []
        for number, line in enumerate(text.splitlines(), 1):
            if line.strip():
                try:
                    items.append(json.loads(line))
                except ValueError:
                    items.append({"_invalid": f"line {number} is not valid JSON"})
    if not items:
        raise HTTPException(400, "No documents found in the file")
    if len(items) > MAX_UPLOAD_DOCS:
        raise HTTPException(413, f"At most {MAX_UPLOAD_DOCS} documents per upload")

    def work():
        added, rejected = [], []
        for index, item in enumerate(items):
            if not isinstance(item, dict) or "_invalid" in item:
                rejected.append({"index": index, "error": item.get("_invalid") if isinstance(item, dict) else "Not a JSON object"})
                continue
            try:
                reply = add_to_engine(from_dataset_format(item))
                added.append({"index": index, "docID": reply["docID"], "ms": reply["ms"]})
            except HTTPException as error:
                rejected.append({"index": index, "error": error.detail})
        return {"added": len(added), "rejected": rejected, "documents": added}

    result = await run_in_threadpool(work)
    if result["added"] == 0:
        raise HTTPException(400, "No document was accepted: " + "; ".join(r["error"] for r in result["rejected"][:3]))
    return result


# ---------------------------------------------------------------- frontend (single-server deployment)
_frontend = Path(os.environ.get("VERIDEX_FRONTEND", ROOT / "frontend" / "dist"))
if _frontend.is_dir():
    app.mount("/", StaticFiles(directory=str(_frontend), html=True), name="frontend")
