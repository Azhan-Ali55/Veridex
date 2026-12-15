import { useEffect, useMemo, useState } from "react";
import FilterPills from "../components/FilterPills";
import Loader from "../components/Loader";
import Pagination from "../components/Pagination";
import ResultCard from "../components/ResultCard";
import SearchBar from "../components/SearchBar";
import { useArchive } from "../archive";
import { href, navigate, type Route } from "../router";
import { api, type Filters, type SearchResponse } from "../services/api";
import { ModeToggle } from "./Home";

const PAGE = 10;

interface State { loading: boolean; data: SearchResponse | null; error: string | null }

// Serves both /search (keyword, true AND) and /semantic (query expansion with related words).
export default function Results({ route, mode }: { route: Route; mode: "keyword" | "semantic" }) {
  const { facets, stats } = useArchive();
  const p = route.params;
  const q = p.get("q") ?? "";
  const filters: Filters = { agency: p.get("agency") || undefined, type: p.get("type") || undefined, from: p.get("from") || undefined, to: p.get("to") || undefined };
  const page = Math.min(100, Math.max(1, Number(p.get("page")) || 1));
  const [text, setText] = useState(q);
  const [state, setState] = useState<State>({ loading: false, data: null, error: null });
  const [retry, setRetry] = useState(0);
  useEffect(() => setText(q), [q]);

  useEffect(() => {
    if (!q) { setState({ loading: false, data: null, error: null }); return; }
    const controller = new AbortController();
    setState((s) => ({ ...s, loading: true, error: null }));
    api.search(q, mode, filters, (page - 1) * PAGE, PAGE, controller.signal)
      .then((data) => setState({ loading: false, data, error: null }))
      .catch((e) => { if (e.name !== "AbortError") setState({ loading: false, data: null, error: e.message }); });
    return () => controller.abort(); // a newer query cancels this one
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [q, mode, filters.agency, filters.type, filters.from, filters.to, page, retry]);

  const go = (patch: Record<string, string | number | undefined>, path = mode === "semantic" ? "/semantic" : "/search") =>
    navigate(path, { q, agency: filters.agency, type: filters.type, from: filters.from, to: filters.to, ...patch });
  const onFilters = (f: Filters) => go({ agency: f.agency, type: f.type, from: f.from, to: f.to, page: undefined });

  const { data, loading, error } = state;
  const terms = useMemo(() => {
    if (!data) return [];
    const related = (data.expansions ?? []).flatMap((e) => e.related.map((r) => r.word));
    return [...data.terms, ...related];
  }, [data]);
  const pages = data ? Math.ceil(Math.min(data.total, 1000) / PAGE) : 0;

  return (
    <div className="container page">
      <div className="results-head">
        <SearchBar value={text} onChange={setText} onSubmit={(t) => go({ q: t, page: undefined })} loading={loading} />
        <div className="results-controls">
          <ModeToggle mode={mode} onChange={(m) => go({ page: undefined }, m === "semantic" ? "/semantic" : "/search")} />
          <FilterPills filters={filters} onChange={onFilters} facets={facets} />
        </div>
      </div>

      {mode === "semantic" && (
        <aside className="panel semantic" aria-label="Semantic search status">
          <strong>Semantic search</strong>{" "}
          {stats && !stats.semantic ? <span className="bad">is not available on this server (no semantic_neighbors.tsv).</span>
            : <span>matches documents that contain each query word <em>or a closely related word</em> (pre-trained GloVe vectors, cosine similarity). Related words count less than the word you typed.</span>}
          {data?.expansions && data.expansions.some((e) => e.related.length) && (
            <ul className="expansions" aria-label="Related terms">
              {data.expansions.map((e) => e.related.length > 0 && (
                <li key={e.word}><b>{e.word}</b> → {e.related.map((r) => <span key={r.word} className="chip static" title={`similarity ${r.similarity.toFixed(2)}`}>{r.word}</span>)}</li>
              ))}
            </ul>
          )}
          {data?.relaxed && <p className="note">No document matched every word, so one word was treated as optional.</p>}
        </aside>
      )}

      {!q && <p className="empty">Type a query above to search the archive{mode === "keyword" ? "; every word you type must appear in a result" : ""}.</p>}
      {loading && <Loader />}
      {error && (
        <div className="banner error" role="alert">
          {error} <button className="link-btn" onClick={() => setRetry((r) => r + 1)}>Try again</button>
        </div>
      )}

      {data && !error && (
        <section aria-live="polite" className={loading ? "dim" : ""}>
          <p className="summary">
            <strong>{data.total.toLocaleString()}</strong> {data.total === 1 ? "result" : "results"} for “{data.query}”
            <span className="dot">·</span>{data.ms < 10 ? data.ms.toFixed(1) : Math.round(data.ms)} ms
            <span className="dot">·</span>{data.mode === "semantic" ? "semantic" : "all words"} match
            {data.total > 1000 && <span className="dot">· showing the top 1,000</span>}
          </p>
          {data.missing.length > 0 && (
            <p className="banner warn">
              No document contains <b>{data.missing.join(", ")}</b>{mode === "keyword" ? " — every word must match. Check the spelling or try semantic search." : "."}
              {mode === "keyword" && <> <a href={href("/semantic", { q, agency: filters.agency, type: filters.type, from: filters.from, to: filters.to })}>Try semantic search</a></>}
            </p>
          )}
          {data.total === 0 && data.missing.length === 0 && <p className="empty">No document contains all of these words{filters.agency || filters.type || filters.from || filters.to ? " with the selected filters" : ""}. Try fewer words or remove a filter.</p>}
          <div className="result-list">
            {data.results.map((d, i) => <ResultCard key={d.docID} doc={d} terms={terms} index={i} showScore />)}
          </div>
          <Pagination page={page} pages={pages} onPage={(n) => { go({ page: n }); window.scrollTo({ top: 0, behavior: "smooth" }); }} />
        </section>
      )}
    </div>
  );
}
