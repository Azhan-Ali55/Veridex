import { useEffect, useState } from "react";
import { BuildingIcon, CloseIcon, MenuIcon, MoonIcon, SunIcon } from "./Icons";
import { href } from "../router";

const LINKS = [
  { path: "/search", label: "Search" },
  { path: "/semantic", label: "Semantic" },
  { path: "/browse", label: "Browse" },
  { path: "/add", label: "Add" },
  { path: "/about", label: "About" },
];

interface Props { path: string; theme: "dark" | "light"; onToggleTheme: () => void }

export default function Header({ path, theme, onToggleTheme }: Props) {
  const [open, setOpen] = useState(false);
  useEffect(() => setOpen(false), [path]);
  return (
    <header className="site-header">
      <a className="brand" href="#/" aria-label="Veridex home">
        <BuildingIcon />
        <span className="brand-word">Veridex</span>
      </a>
      <nav id="main-nav" className={`nav ${open ? "open" : ""}`} aria-label="Main">
        {LINKS.map((l) => (
          <a key={l.path} href={href(l.path)} className={path === l.path ? "active" : ""} aria-current={path === l.path ? "page" : undefined}>
            {l.label}
          </a>
        ))}
      </nav>
      <button className="icon-btn theme-toggle" onClick={onToggleTheme} aria-label={`Switch to ${theme === "dark" ? "light" : "dark"} theme`}>
        {theme === "dark" ? <SunIcon /> : <MoonIcon />}
      </button>
      <button className="icon-btn menu-toggle" aria-expanded={open} aria-controls="main-nav" aria-label="Menu" onClick={() => setOpen(!open)}>
        {open ? <CloseIcon /> : <MenuIcon />}
      </button>
    </header>
  );
}
