interface Props { page: number; pages: number; onPage: (p: number) => void }

export default function Pagination({ page, pages, onPage }: Props) {
  if (pages <= 1) return null;
  const shown: (number | "…")[] = [];
  for (let p = 1; p <= pages; p++) {
    if (p === 1 || p === pages || Math.abs(p - page) <= 1) shown.push(p);
    else if (shown[shown.length - 1] !== "…") shown.push("…");
  }
  return (
    <nav className="pagination" aria-label="Pagination">
      <button disabled={page <= 1} onClick={() => onPage(page - 1)}>‹ Previous</button>
      {shown.map((p, i) =>
        p === "…" ? <span key={`g${i}`} className="gap" aria-hidden>…</span> : (
          <button key={p} className={p === page ? "current" : ""} aria-current={p === page ? "page" : undefined} aria-label={`Page ${p}`} onClick={() => onPage(p)}>{p}</button>
        )
      )}
      <button disabled={page >= pages} onClick={() => onPage(page + 1)}>Next ›</button>
    </nav>
  );
}
