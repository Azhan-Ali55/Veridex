import { useMemo, useSyncExternalStore } from "react";

// Tiny hash router (#/search?q=...). A hash route never collides with the API's own paths
// (/search, /browse, ...), so the API can serve this app from the same origin.

export interface Route { path: string; params: URLSearchParams }

const subscribe = (cb: () => void) => {
  window.addEventListener("hashchange", cb);
  return () => window.removeEventListener("hashchange", cb);
};
const snapshot = () => window.location.hash;

export function useRoute(): Route {
  const hash = useSyncExternalStore(subscribe, snapshot, () => "");
  return useMemo(() => {
    const [path, query] = hash.replace(/^#/, "").split("?");
    return { path: path || "/", params: new URLSearchParams(query ?? "") };
  }, [hash]);
}

export function href(path: string, params: Record<string, string | number | undefined> = {}): string {
  const q = new URLSearchParams();
  for (const [k, v] of Object.entries(params)) if (v !== undefined && v !== "") q.set(k, String(v));
  const s = q.toString();
  return `#${path}${s ? "?" + s : ""}`;
}

export function navigate(path: string, params: Record<string, string | number | undefined> = {}) {
  window.location.hash = href(path, params).slice(1);
}
