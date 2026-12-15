import { Suspense, lazy, useCallback, useEffect, useState } from "react";
import Header from "./components/Header";
import Loader from "./components/Loader";
import { ToastProvider } from "./components/Toasts";
import { ArchiveProvider } from "./archive";
import { useRoute } from "./router";
import Home from "./pages/Home";
import Results from "./pages/Results";

const Browse = lazy(() => import("./pages/Browse"));
const AddDocuments = lazy(() => import("./pages/AddDocuments"));
const About = lazy(() => import("./pages/About"));

type Theme = "dark" | "light";

function useTheme(): [Theme, () => void] {
  const [theme, setTheme] = useState<Theme>(() => (document.documentElement.getAttribute("data-theme") as Theme) || "dark");
  useEffect(() => {
    document.documentElement.setAttribute("data-theme", theme);
    document.querySelector('meta[name="theme-color"]')?.setAttribute("content", theme === "dark" ? "#101116" : "#F5ECD7");
    try { localStorage.setItem("veridex-theme", theme); } catch { /* private mode */ }
  }, [theme]);
  return [theme, useCallback(() => setTheme((t) => (t === "dark" ? "light" : "dark")), [])];
}

export default function App() {
  const route = useRoute();
  const [theme, toggleTheme] = useTheme();
  const path = route.path;

  useEffect(() => { if (path !== "/search" && path !== "/semantic") window.scrollTo(0, 0); }, [path]);
  useEffect(() => {
    const names: Record<string, string> = { "/": "Veridex — Federal Register Archive", "/search": "Search", "/semantic": "Semantic search", "/browse": "Browse", "/add": "Add documents", "/about": "About" };
    document.title = path === "/" ? names["/"] : `${names[path] ?? "Veridex"} · Veridex`;
  }, [path]);

  return (
    <ToastProvider>
      <ArchiveProvider>
        <a className="skip" href="#main">Skip to content</a>
        <Header path={path} theme={theme} onToggleTheme={toggleTheme} />
        <main id="main" tabIndex={-1}>
          <Suspense fallback={<div className="container page"><Loader label="Loading…" /></div>}>
            {path === "/" && <Home />}
            {path === "/search" && <Results route={route} mode="keyword" />}
            {path === "/semantic" && <Results route={route} mode="semantic" />}
            {path === "/browse" && <Browse route={route} />}
            {path === "/add" && <AddDocuments />}
            {path === "/about" && <About />}
            {!["/", "/search", "/semantic", "/browse", "/add", "/about"].includes(path) && (
              <div className="container page narrow"><h1 className="page-title">Page not found</h1><p><a href="#/">Back to the archive</a></p></div>
            )}
          </Suspense>
        </main>
        <footer className="site-footer">
          <span>Veridex · U.S. Federal Register archive (public domain)</span>
          <span>Built for CS-250 Data Structures &amp; Algorithms</span>
        </footer>
      </ArchiveProvider>
    </ToastProvider>
  );
}
