import { createContext, useContext, useEffect, useState, type ReactNode } from "react";
import { api, type Facets, type Stats } from "./services/api";

interface Archive { stats: Stats | null; facets: Facets | null; error: string | null; refresh: () => void }
const Ctx = createContext<Archive>({ stats: null, facets: null, error: null, refresh: () => {} });
export const useArchive = () => useContext(Ctx);

// Loads real archive statistics and facet counts (agencies, types, years) once, and again after documents are added.
export function ArchiveProvider({ children }: { children: ReactNode }) {
  const [stats, setStats] = useState<Stats | null>(null);
  const [facets, setFacets] = useState<Facets | null>(null);
  const [error, setError] = useState<string | null>(null);
  const [tick, setTick] = useState(0);
  useEffect(() => {
    const c = new AbortController();
    Promise.all([api.stats(c.signal), api.facets(c.signal)])
      .then(([s, f]) => { setStats(s); setFacets(f); setError(null); })
      .catch((e) => { if (e.name !== "AbortError") setError(e.message); });
    return () => c.abort();
  }, [tick]);
  return <Ctx.Provider value={{ stats, facets, error, refresh: () => setTick((t) => t + 1) }}>{children}</Ctx.Provider>;
}
