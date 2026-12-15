import { useEffect, useRef, useState } from "react";
import Columns from "../components/Columns";
import FilterPills from "../components/FilterPills";
import SearchBar from "../components/SearchBar";
import { useArchive } from "../archive";
import { navigate } from "../router";
import type { Filters } from "../services/api";

const EXAMPLES = ["environmental protection", "federal register", "energy regulation", "public comment", "fishing vessels"];

export function ModeToggle({ mode, onChange }: { mode: "keyword" | "semantic"; onChange: (m: "keyword" | "semantic") => void }) {
  return (
    <div className="seg" role="radiogroup" aria-label="Search mode">
      {(["keyword", "semantic"] as const).map((m) => (
        <button key={m} type="button" role="radio" aria-checked={mode === m} className={mode === m ? "on" : ""} onClick={() => onChange(m)}>
          {m === "keyword" ? "Keyword" : "Semantic"}
        </button>
      ))}
    </div>
  );
}

export default function Home() {
  const { stats, facets, error } = useArchive();
  const [q, setQ] = useState("");
  const [filters, setFilters] = useState<Filters>({});
  const [mode, setMode] = useState<"keyword" | "semantic">("keyword");
  const hero = useRef<HTMLElement>(null);

  // Subtle architectural parallax: one rAF-throttled pointer listener, skipped for reduced motion.
  useEffect(() => {
    const el = hero.current;
    if (!el || window.matchMedia("(prefers-reduced-motion: reduce)").matches) return;
    let frame = 0;
    const move = (e: PointerEvent) => {
      if (frame) return;
      frame = requestAnimationFrame(() => {
        frame = 0;
        const r = el.getBoundingClientRect();
        el.style.setProperty("--px", String(((e.clientX - r.left) / r.width - 0.5) * 2));
        el.style.setProperty("--py", String(((e.clientY - r.top) / r.height - 0.5) * 2));
      });
    };
    el.addEventListener("pointermove", move);
    return () => { el.removeEventListener("pointermove", move); cancelAnimationFrame(frame); };
  }, []);

  const go = (text: string) => navigate(mode === "semantic" ? "/semantic" : "/search", { q: text, agency: filters.agency, type: filters.type, from: filters.from, to: filters.to });

  return (
    <>
      <section className="hero" ref={hero} aria-labelledby="hero-title">
        <div className="hero-art left"><Columns /></div>
        <div className="hero-art right"><Columns /></div>
        <div className="hero-shade" />
        <div className="hero-inner">
          <h1 id="hero-title" className="hero-title">Veridex</h1>
          <p className="hero-sub">Explore the Federal Register Archive</p>
          <SearchBar value={q} onChange={setQ} onSubmit={go} large autoFocus />
          <FilterPills filters={filters} onChange={setFilters} facets={facets} />
          <ModeToggle mode={mode} onChange={setMode} />
          <p className="try">
            <span>Try:</span>
            {EXAMPLES.map((e) => <button key={e} type="button" className="chip" onClick={() => { setQ(e); go(e); }}>{e}</button>)}
          </p>
        </div>
      </section>

      <section className="container stats" aria-label="Archive statistics">
        {error && <div className="banner error" role="alert">The archive is unavailable: {error}</div>}
        {stats && !stats.fullDataset && (
          <div className="banner warn" role="status">
            This server is running a development index of {stats.archiveDocuments.toLocaleString()} documents, not the full archive
            (at least {stats.minDocuments.toLocaleString()}).
          </div>
        )}
        <dl className="tiles">
          <Tile label="Documents" value={stats ? stats.documents.toLocaleString() : "—"} />
          <Tile label="Agencies" value={facets ? facets.agencies.length.toLocaleString() : "—"} />
          <Tile label="Published" value={facets && facets.dateMin ? `${facets.dateMin.slice(0, 4)} – ${facets.dateMax.slice(0, 4)}` : "—"} />
          <Tile label="Indexed words" value={stats ? stats.words.toLocaleString() : "—"} />
        </dl>
      </section>
    </>
  );
}

function Tile({ label, value }: { label: string; value: string }) {
  return <div className="tile"><dt>{label}</dt><dd>{value}</dd></div>;
}
