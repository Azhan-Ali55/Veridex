// The only place that talks to the Veridex API. Shapes mirror the real responses of api/api.py.

const BASE = (import.meta.env.VITE_API_URL ?? "").replace(/\/$/, "");

export interface ArchiveDoc {
  docID: number;
  documentNumber: string;
  title: string;
  abstract: string;
  snippet: string;
  url: string;
  date: number;
  dateText: string;
  type: string;
  agencies: string[];
  added: boolean;
  score?: number;
}

export interface Related { word: string; similarity: number }
export interface Expansion { word: string; related: Related[] }

export interface SearchResponse {
  query: string;
  mode: "keyword" | "semantic";
  terms: string[];
  missing: string[];
  total: number;
  offset: number;
  limit: number;
  results: ArchiveDoc[];
  ms: number;
  expansions?: Expansion[];
  relaxed?: boolean;
}

export interface BrowseResponse { total: number; offset: number; limit: number; sort: string; results: ArchiveDoc[]; ms: number }
export interface AutocompleteResponse { suggestions: string[]; prefix: string; ms: number }
export interface Facets {
  agencies: { name: string; count: number }[];
  types: { name: string; count: number }[];
  years: { year: number; count: number }[];
  dateMin: string;
  dateMax: string;
}
export interface Stats {
  documents: number;
  archiveDocuments: number;
  addedDocuments: number;
  words: number;
  barrels: number;
  semantic: boolean;
  semanticWords: number;
  fullDataset: boolean;
  minDocuments: number;
  startupMs: number;
}
export interface AddResult { added: boolean; docID: number; tokens?: number; ms: number }
export interface UploadResult {
  added: number;
  rejected: { index: number; error: string }[];
  documents: { index: number; docID: number; ms: number }[];
}
export interface NewDocument {
  title: string; abstract: string; body: string; url: string; date: string; type: string; agencies: string[];
}

export interface Filters { agency?: string; type?: string; from?: string; to?: string }

export class ApiError extends Error {
  status: number;
  constructor(message: string, status: number) {
    super(message);
    this.status = status;
  }
}

function describe(detail: unknown): string {
  if (typeof detail === "string") return detail;
  if (Array.isArray(detail)) {
    // FastAPI validation errors: [{loc: [...], msg: "..."}]
    return detail.map((d) => `${(d.loc ?? []).slice(1).join(".")}: ${d.msg}`).join("; ");
  }
  return "Unexpected error";
}

async function request<T>(path: string, init: RequestInit = {}): Promise<T> {
  let response: Response;
  try {
    response = await fetch(BASE + path, init);
  } catch (error) {
    if ((error as DOMException).name === "AbortError") throw error;
    throw new ApiError("Cannot reach the Veridex API. Is the backend running?", 0);
  }
  if (!response.ok) {
    let message = `Request failed (${response.status})`;
    try {
      message = describe((await response.json()).detail);
    } catch {
      /* body was not JSON */
    }
    throw new ApiError(message, response.status);
  }
  return (await response.json()) as T;
}

function query(params: Record<string, string | number | undefined>): string {
  const q = new URLSearchParams();
  for (const [k, v] of Object.entries(params)) if (v !== undefined && v !== "") q.set(k, String(v));
  return q.toString();
}

const filterParams = (f: Filters) => ({ agency: f.agency, type: f.type, date_from: f.from, date_to: f.to });

export const api = {
  search: (q: string, mode: "keyword" | "semantic", f: Filters, offset: number, limit: number, signal?: AbortSignal) =>
    request<SearchResponse>(`/${mode === "semantic" ? "semantic" : "search"}?${query({ q, ...filterParams(f), offset, limit })}`, { signal }),
  browse: (f: Filters, sort: string, offset: number, limit: number, signal?: AbortSignal) =>
    request<BrowseResponse>(`/browse?${query({ ...filterParams(f), sort, offset, limit })}`, { signal }),
  autocomplete: (q: string, signal?: AbortSignal) =>
    request<AutocompleteResponse>(`/autocomplete?${query({ q })}`, { signal }),
  facets: (signal?: AbortSignal) => request<Facets>("/facets", { signal }),
  stats: (signal?: AbortSignal) => request<Stats>("/stats", { signal }),
  addDocument: (doc: NewDocument) =>
    request<AddResult>("/documents", { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(doc) }),
  addText: (text: string) =>
    request<AddResult>("/documents/text", { method: "POST", headers: { "Content-Type": "text/plain; charset=utf-8" }, body: text }),
  uploadJson: (text: string) =>
    request<UploadResult>("/documents/upload", { method: "POST", headers: { "Content-Type": "application/json" }, body: text }),
};
