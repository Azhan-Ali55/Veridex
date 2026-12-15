import { useId, useState, type DragEvent, type FormEvent } from "react";
import Loader from "../components/Loader";
import { useToast } from "../components/Toasts";
import { useArchive } from "../archive";
import { href } from "../router";
import { api, type AddResult, type UploadResult } from "../services/api";

type Tab = "json" | "text" | "manual";
const MAX_BYTES = 50 * 1024 * 1024;
const TYPES = ["Rule", "Proposed Rule", "Notice", "Presidential", "Other"];

interface Outcome { kind: "success" | "error"; message: string; search?: string; details?: string[] }

function parseDocs(text: string): unknown[] {
  try {
    const v = JSON.parse(text);
    return Array.isArray(v) ? v : [v];
  } catch {
    return text.split(/\r?\n/).filter((l) => l.trim()).map((l) => JSON.parse(l)); // JSON Lines
  }
}

export default function AddDocuments() {
  const [tab, setTab] = useState<Tab>("json");
  const [busy, setBusy] = useState(false);
  const [outcome, setOutcome] = useState<Outcome | null>(null);
  const toast = useToast();
  const { refresh } = useArchive();

  const run = async (work: () => Promise<Outcome>) => {
    setBusy(true);
    setOutcome(null);
    try {
      const o = await work();
      setOutcome(o);
      toast(o.kind, o.message);
      if (o.kind === "success") refresh();
    } catch (e) {
      const message = (e as Error).message;
      setOutcome({ kind: "error", message });
      toast("error", message);
    } finally {
      setBusy(false);
    }
  };

  return (
    <div className="container page narrow">
      <h1 className="page-title">Add documents</h1>
      <p className="lead">New documents are indexed immediately, saved to disk, and appear in search results (with the same ranking) as soon as the confirmation shows.</p>
      <div className="tabs" role="tablist" aria-label="How to add a document">
        {([["json", "JSON file"], ["text", "Text file"], ["manual", "Manual entry"]] as [Tab, string][]).map(([id, label]) => (
          <button key={id} role="tab" id={`tab-${id}`} aria-selected={tab === id} aria-controls={`panel-${id}`} className={tab === id ? "on" : ""} onClick={() => { setTab(id); setOutcome(null); }}>{label}</button>
        ))}
      </div>
      <div className="panel" role="tabpanel" id={`panel-${tab}`} aria-labelledby={`tab-${tab}`}>
        {tab === "json" && <JsonTab run={run} busy={busy} />}
        {tab === "text" && <TextTab run={run} busy={busy} />}
        {tab === "manual" && <ManualTab run={run} busy={busy} />}
      </div>
      <div aria-live="polite">
        {busy && <Loader label="Indexing…" />}
        {outcome && (
          <div className={`banner ${outcome.kind === "success" ? "ok" : "error"}`} role={outcome.kind === "error" ? "alert" : "status"}>
            <strong>{outcome.kind === "success" ? "Indexed." : "Not added."}</strong> {outcome.message}
            {outcome.details && <ul>{outcome.details.map((d) => <li key={d}>{d}</li>)}</ul>}
            {outcome.search && <> <a href={href("/search", { q: outcome.search })}>Search for it →</a></>}
          </div>
        )}
      </div>
    </div>
  );
}

type TabProps = { run: (w: () => Promise<Outcome>) => Promise<void>; busy: boolean };

function FileDrop({ id, accept, onText, hint }: { id: string; accept: string; onText: (text: string, name: string) => void; hint: string }) {
  const [over, setOver] = useState(false);
  const [error, setError] = useState<string | null>(null);
  const read = async (file?: File) => {
    if (!file) return;
    if (file.size > MAX_BYTES) { setError("The file is larger than 50 MB."); return; }
    setError(null);
    onText(await file.text(), file.name);
  };
  const drop = (e: DragEvent) => { e.preventDefault(); setOver(false); void read(e.dataTransfer.files[0]); };
  return (
    <div>
      <label htmlFor={id} className={`drop ${over ? "over" : ""}`} onDragOver={(e) => { e.preventDefault(); setOver(true); }} onDragLeave={() => setOver(false)} onDrop={drop}>
        <span>Drop a file here or <u>choose one</u></span>
        <small>{hint}</small>
        <input id={id} type="file" accept={accept} onChange={(e) => void read(e.target.files?.[0])} />
      </label>
      {error && <p className="field-error" role="alert">{error}</p>}
    </div>
  );
}

function JsonTab({ run, busy }: TabProps) {
  const id = useId();
  const [text, setText] = useState("");
  const [name, setName] = useState("");
  const [check, setCheck] = useState<{ count: number; first: string } | { error: string } | null>(null);
  const load = (t: string, n: string) => {
    setText(t); setName(n);
    try {
      const docs = parseDocs(t);
      const first = docs[0] as { title?: string } | undefined;
      if (docs.length === 0) setCheck({ error: "The file contains no documents." });
      else if (docs.length > 500) setCheck({ error: `The file has ${docs.length} documents; at most 500 per upload.` });
      else setCheck({ count: docs.length, first: String(first?.title ?? "(no title)") });
    } catch { setCheck({ error: "This is not valid JSON or JSON Lines." }); }
  };
  const submit = (e: FormEvent) => {
    e.preventDefault();
    void run(async () => {
      const r: UploadResult = await api.uploadJson(text);
      const rejected = r.rejected.map((x) => `Document ${x.index + 1}: ${x.error}`);
      return { kind: "success", message: `${r.added} document${r.added === 1 ? "" : "s"} added${rejected.length ? `, ${rejected.length} rejected` : ""}.`, details: rejected, search: undefined };
    });
  };
  const ok = check && "count" in check;
  return (
    <form onSubmit={submit}>
      <FileDrop id={`${id}-f`} accept=".json,.jsonl,application/json" onText={load} hint="One document, a list of documents, or JSON Lines. Dataset fields (title, abstract, text, html_url, publication_date, agency_names, type) or the form fields below." />
      {check && "error" in check && <p className="field-error" role="alert">{check.error}</p>}
      {ok && <p className="field-ok">{name}: {check.count} document{check.count === 1 ? "" : "s"} found. First title: “{check.first}”.</p>}
      <button className="btn" type="submit" disabled={busy || !ok}>Add to archive</button>
    </form>
  );
}

function TextTab({ run, busy }: TabProps) {
  const id = useId();
  const [text, setText] = useState("");
  const title = text.trim().split("\n")[0] ?? "";
  const submit = (e: FormEvent) => {
    e.preventDefault();
    void run(async () => {
      const r: AddResult = await api.addText(text);
      return { kind: "success", message: `“${title.slice(0, 80)}” indexed in ${r.ms.toFixed(1)} ms (document ${r.docID}).`, search: title };
    });
  };
  return (
    <form onSubmit={submit}>
      <FileDrop id={`${id}-f`} accept=".txt,text/plain" onText={(t) => setText(t)} hint="Plain text: the first line is the title, the rest is the body." />
      <label htmlFor={`${id}-t`}>Or paste text (first line = title)</label>
      <textarea id={`${id}-t`} rows={8} value={text} onChange={(e) => setText(e.target.value)} />
      {text.trim() === "" && <p className="field-hint">Nothing to add yet.</p>}
      <button className="btn" type="submit" disabled={busy || !text.trim()}>Add to archive</button>
    </form>
  );
}

function ManualTab({ run, busy }: TabProps) {
  const id = useId();
  const [f, setF] = useState({ title: "", abstract: "", body: "", url: "", date: new Date().toISOString().slice(0, 10), type: "Notice", agencies: "" });
  const [tried, setTried] = useState(false);
  const set = (k: keyof typeof f) => (e: { target: { value: string } }) => setF({ ...f, [k]: e.target.value });
  const errors: Record<string, string> = {};
  if (!f.title.trim()) errors.title = "A title is required.";
  if (f.url && !/^https?:\/\//i.test(f.url)) errors.url = "The URL must start with http:// or https://.";
  if (!/^\d{4}-\d{2}-\d{2}$/.test(f.date)) errors.date = "Enter a date.";
  const submit = (e: FormEvent) => {
    e.preventDefault();
    setTried(true);
    if (Object.keys(errors).length) return;
    void run(async () => {
      const r = await api.addDocument({ ...f, title: f.title.trim(), agencies: f.agencies.split(",").map((a) => a.trim()).filter(Boolean) });
      return { kind: "success", message: `“${f.title.trim().slice(0, 80)}” indexed in ${r.ms.toFixed(1)} ms (document ${r.docID}).`, search: f.title.trim() };
    });
  };
  const err = (k: string) => (tried && errors[k] ? <p className="field-error" id={`${id}-${k}-e`} role="alert">{errors[k]}</p> : null);
  return (
    <form onSubmit={submit} noValidate>
      <label htmlFor={`${id}-title`}>Title *</label>
      <input id={`${id}-title`} value={f.title} onChange={set("title")} maxLength={1000} aria-invalid={tried && !!errors.title} aria-describedby={`${id}-title-e`} />
      {err("title")}
      <label htmlFor={`${id}-abs`}>Abstract</label>
      <textarea id={`${id}-abs`} rows={3} value={f.abstract} onChange={set("abstract")} />
      <label htmlFor={`${id}-body`}>Text</label>
      <textarea id={`${id}-body`} rows={7} value={f.body} onChange={set("body")} />
      <div className="grid2">
        <div><label htmlFor={`${id}-date`}>Publication date</label><input id={`${id}-date`} type="date" value={f.date} onChange={set("date")} />{err("date")}</div>
        <div><label htmlFor={`${id}-type`}>Document type</label>
          <select id={`${id}-type`} value={f.type} onChange={set("type")}>{TYPES.map((t) => <option key={t}>{t}</option>)}</select></div>
      </div>
      <label htmlFor={`${id}-ag`}>Agencies <small>(comma-separated)</small></label>
      <input id={`${id}-ag`} value={f.agencies} onChange={set("agencies")} placeholder="Environmental Protection Agency, Energy Department" />
      <label htmlFor={`${id}-url`}>URL</label>
      <input id={`${id}-url`} value={f.url} onChange={set("url")} placeholder="https://www.federalregister.gov/…" aria-describedby={`${id}-url-e`} />
      {err("url")}
      <button className="btn" type="submit" disabled={busy}>Add to archive</button>
    </form>
  );
}
