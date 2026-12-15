import { memo, useMemo } from "react";
import type { ArchiveDoc } from "../services/api";
import { LinkIcon } from "./Icons";

const escape = (s: string) => s.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");

export function Highlight({ text, terms }: { text: string; terms: string[] }) {
  const parts = useMemo(() => {
    const words = terms.filter(Boolean).map(escape);
    if (!words.length || !text) return [text];
    return text.split(new RegExp(`(${words.join("|")})`, "gi"));
  }, [text, terms]);
  const lower = useMemo(() => new Set(terms.map((t) => t.toLowerCase())), [terms]);
  return <>{parts.map((p, i) => (lower.has(p.toLowerCase()) ? <mark key={i}>{p}</mark> : <span key={i}>{p}</span>))}</>;
}

interface Props { doc: ArchiveDoc; terms: string[]; index: number; showScore: boolean }

function ResultCard({ doc, terms, index, showScore }: Props) {
  const body = doc.abstract || doc.snippet;
  return (
    <article className="result" style={{ animationDelay: `${Math.min(index, 8) * 35}ms` }}>
      <h3 className="result-title">
        {doc.url ? (
          <a href={doc.url} target="_blank" rel="noopener noreferrer">
            <Highlight text={doc.title} terms={terms} /> <LinkIcon className="ext" />
            <span className="sr-only"> (opens the Federal Register page in a new tab)</span>
          </a>
        ) : (
          <Highlight text={doc.title} terms={terms} />
        )}
      </h3>
      <div className="meta">
        {doc.dateText && <time dateTime={doc.dateText}>{formatDate(doc.dateText)}</time>}
        <span className={`badge type-${doc.type.replace(/\s/g, "").toLowerCase()}`}>{doc.type}</span>
        {doc.agencies.slice(0, 2).map((a) => <span key={a} className="agency">{a}</span>)}
        {doc.agencies.length > 2 && <span className="agency more" title={doc.agencies.slice(2).join(", ")}>+{doc.agencies.length - 2}</span>}
        {doc.added && <span className="badge added">Added</span>}
      </div>
      {body && <p className="result-body"><Highlight text={body} terms={terms} /></p>}
      <div className="result-foot">
        {doc.documentNumber && <span>No. {doc.documentNumber}</span>}
        {showScore && doc.score !== undefined && <span title="BM25 + proximity + metadata score">Relevance {doc.score.toFixed(2)}</span>}
        {doc.url && <span className="url" title={doc.url}>{doc.url.replace(/^https?:\/\//, "")}</span>}
      </div>
    </article>
  );
}

export function formatDate(iso: string): string {
  const [y, m, d] = iso.split("-").map(Number);
  return new Date(Date.UTC(y, m - 1, d)).toLocaleDateString("en-US", { year: "numeric", month: "short", day: "numeric", timeZone: "UTC" });
}

export default memo(ResultCard);
