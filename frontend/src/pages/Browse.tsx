import { useEffect, useState } from "react";
import Loader from "../components/Loader";
import Pagination from "../components/Pagination";
import ResultCard from "../components/ResultCard";
import { useArchive } from "../archive";
import { navigate, type Route } from "../router";
import { api, type BrowseResponse } from "../services/api";

const PAGE = 10;

export default function Browse({ route }: { route: Route }) {
  const { facets } = useArchive();
  const p = route.params;
  const agency = p.get("agency") || "";
  const type = p.get("type") || "";
  const year = p.get("year") || "";
  const sort = p.get("sort") || "date_desc";
  const page = Math.min(100, Math.max(1, Number(p.get("page")) || 1));
  const [data, setData] = useState<BrowseResponse | null>(null);
  const [loading, setLoading] = useState(true);
  const [error, setError] = useState<string | null>(null);
  const [text, setText] = useState("");

  useEffect(() => {
    const c = new AbortController();
    setLoading(true);
    setError(null);
    api.browse({ agency, type, from: year ? `${year}-01-01` : undefined, to: year ? `${year}-12-31` : undefined }, sort, (page - 1) * PAGE, PAGE, c.signal)
      .then((d) => { setData(d); setLoading(false); })
      .catch((e) => { if (e.name !== "AbortError") { setError(e.message); setLoading(false); } });
    return () => c.abort();
  }, [agency, type, year, sort, page]);

  const set = (patch: Record<string, string | undefined>) => navigate("/browse", { agency, type, year, sort, ...patch, page: undefined });
  const pages = data ? Math.ceil(Math.min(data.total, 1000) / PAGE) : 0;

  return (
    <div className="container page">
      <h1 className="page-title">Browse the archive</h1>
      <div className="filters-row">
        <label>Agency
          <select value={agency} onChange={(e) => set({ agency: e.target.value })}>
            <option value="">All agencies</option>
            {facets?.agencies.slice(0, 300).map((a) => <option key={a.name} value={a.name}>{a.name} ({a.count.toLocaleString()})</option>)}
          </select>
        </label>
        <label>Category
          <select value={type} onChange={(e) => set({ type: e.target.value })}>
            <option value="">All categories</option>
            {facets?.types.map((t) => <option key={t.name} value={t.name}>{t.name} ({t.count.toLocaleString()})</option>)}
          </select>
        </label>
        <label>Year
          <select value={year} onChange={(e) => set({ year: e.target.value })}>
            <option value="">All years</option>
            {[...(facets?.years ?? [])].reverse().map((y) => <option key={y.year} value={y.year}>{y.year} ({y.count.toLocaleString()})</option>)}
          </select>
        </label>
        <label>Sort by
          <select value={sort} onChange={(e) => set({ sort: e.target.value })}>
            <option value="date_desc">Newest first</option>
            <option value="date_asc">Oldest first</option>
            <option value="agency">Agency (A–Z)</option>
          </select>
        </label>
      </div>
      <form className="inline-search" onSubmit={(e) => { e.preventDefault(); if (text.trim()) navigate("/search", { q: text.trim(), agency, type, from: year ? `${year}-01-01` : undefined, to: year ? `${year}-12-31` : undefined }); }}>
        <label htmlFor="within" className="sr-only">Search within these filters</label>
        <input id="within" value={text} onChange={(e) => setText(e.target.value)} placeholder="Search within these filters…" />
        <button type="submit" className="btn">Search</button>
      </form>

      {loading && <Loader label="Loading documents…" />}
      {error && <div className="banner error" role="alert">{error}</div>}
      {data && !error && (
        <section aria-live="polite" className={loading ? "dim" : ""}>
          <p className="summary"><strong>{data.total.toLocaleString()}</strong> documents<span className="dot">·</span>{Math.round(data.ms)} ms</p>
          {data.total === 0 && <p className="empty">No documents match these filters.</p>}
          <div className="result-list">{data.results.map((d, i) => <ResultCard key={d.docID} doc={d} terms={[]} index={i} showScore={false} />)}</div>
          <Pagination page={page} pages={pages} onPage={(n) => { navigate("/browse", { agency, type, year, sort, page: n }); window.scrollTo({ top: 0, behavior: "smooth" }); }} />
        </section>
      )}
    </div>
  );
}
