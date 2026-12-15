import { useEffect, useRef, useState, type ReactNode } from "react";
import type { Facets, Filters } from "../services/api";
import { ChevronIcon } from "./Icons";

interface Props { filters: Filters; onChange: (f: Filters) => void; facets: Facets | null }

function Pop({ label, active, children }: { label: string; active: boolean; children: (close: () => void) => ReactNode }) {
  const [open, setOpen] = useState(false);
  const box = useRef<HTMLDivElement>(null);
  useEffect(() => {
    if (!open) return;
    const away = (e: MouseEvent) => { if (!box.current?.contains(e.target as Node)) setOpen(false); };
    const esc = (e: KeyboardEvent) => { if (e.key === "Escape") setOpen(false); };
    document.addEventListener("mousedown", away);
    document.addEventListener("keydown", esc);
    return () => { document.removeEventListener("mousedown", away); document.removeEventListener("keydown", esc); };
  }, [open]);
  return (
    <div className="pop" ref={box}>
      <button type="button" className={`pill ${active ? "on" : ""}`} aria-haspopup="true" aria-expanded={open} onClick={() => setOpen(!open)}>
        {label} <ChevronIcon className={open ? "flip" : ""} />
      </button>
      <div className={`pop-panel ${open ? "show" : ""}`} hidden={!open}>{open && children(() => setOpen(false))}</div>
    </div>
  );
}

// "All  Agencies v  Date v  Categories v" row from the design.
export default function FilterPills({ filters, onChange, facets }: Props) {
  const [find, setFind] = useState("");
  const none = !filters.agency && !filters.type && !filters.from && !filters.to;
  const agencies = (facets?.agencies ?? []).filter((a) => a.name.toLowerCase().includes(find.toLowerCase())).slice(0, 60);
  const dateLabel = filters.from || filters.to ? `${filters.from ?? "…"} – ${filters.to ?? "…"}` : "Date";
  return (
    <div className="pills" role="group" aria-label="Filters">
      <button type="button" className={`pill ${none ? "on" : ""}`} onClick={() => onChange({})}>All</button>
      <Pop label={filters.agency ? truncate(filters.agency) : "Agencies"} active={!!filters.agency}>
        {(close) => (
          <>
            <label className="sr-only" htmlFor="agency-find">Find an agency</label>
            <input id="agency-find" className="pop-find" placeholder="Find an agency…" value={find} onChange={(e) => setFind(e.target.value)} autoFocus />
            <ul className="pop-list">
              {filters.agency && <li><button type="button" onClick={() => { onChange({ ...filters, agency: undefined }); close(); }}>Any agency</button></li>}
              {agencies.map((a) => (
                <li key={a.name}>
                  <button type="button" onClick={() => { onChange({ ...filters, agency: a.name }); close(); }}>
                    <span>{a.name}</span><em>{a.count.toLocaleString()}</em>
                  </button>
                </li>
              ))}
              {facets && agencies.length === 0 && <li className="pop-empty">No agency matches</li>}
            </ul>
          </>
        )}
      </Pop>
      <Pop label={dateLabel} active={!!(filters.from || filters.to)}>
        {(close) => (
          <div className="pop-dates">
            <label>From<input type="date" min={facets?.dateMin} max={filters.to ?? facets?.dateMax} value={filters.from ?? ""} onChange={(e) => onChange({ ...filters, from: e.target.value || undefined })} /></label>
            <label>To<input type="date" min={filters.from ?? facets?.dateMin} max={facets?.dateMax} value={filters.to ?? ""} onChange={(e) => onChange({ ...filters, to: e.target.value || undefined })} /></label>
            <div className="pop-row">
              <button type="button" className="link-btn" onClick={() => { onChange({ ...filters, from: undefined, to: undefined }); close(); }}>Clear</button>
              <button type="button" className="link-btn" onClick={close}>Done</button>
            </div>
          </div>
        )}
      </Pop>
      <Pop label={filters.type ?? "Categories"} active={!!filters.type}>
        {(close) => (
          <ul className="pop-list">
            {filters.type && <li><button type="button" onClick={() => { onChange({ ...filters, type: undefined }); close(); }}>Any category</button></li>}
            {(facets?.types ?? []).map((t) => (
              <li key={t.name}>
                <button type="button" onClick={() => { onChange({ ...filters, type: t.name }); close(); }}>
                  <span>{t.name}</span><em>{t.count.toLocaleString()}</em>
                </button>
              </li>
            ))}
          </ul>
        )}
      </Pop>
    </div>
  );
}

const truncate = (s: string) => (s.length > 26 ? s.slice(0, 25) + "…" : s);
