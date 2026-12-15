import { memo, useEffect, useId, useRef, useState, type KeyboardEvent } from "react";
import { api } from "../services/api";
import { SearchIcon } from "./Icons";

interface Props {
  value: string;
  onChange: (v: string) => void;
  onSubmit: (q: string) => void;
  loading?: boolean;
  autoFocus?: boolean;
  placeholder?: string;
  large?: boolean;
}

// Search box with Trie-backed autocomplete: debounced, cancels outdated requests, keyboard navigable (combobox pattern).
function SearchBar({ value, onChange, onSubmit, loading, autoFocus, placeholder = "Search documents, topics, or agencies...", large }: Props) {
  const [items, setItems] = useState<string[]>([]);
  const [open, setOpen] = useState(false);
  const [active, setActive] = useState(-1);
  const [error, setError] = useState(false);
  const listId = useId();
  const input = useRef<HTMLInputElement>(null);
  const suppress = useRef(false); // do not reopen the list right after a suggestion was chosen

  useEffect(() => {
    if (suppress.current) { suppress.current = false; return; }
    const text = value.trim();
    if (!text || /[^a-z0-9 ]/i.test(text)) { setItems([]); return; }
    const controller = new AbortController();
    const timer = window.setTimeout(async () => {
      try {
        const r = await api.autocomplete(value.replace(/^\s+/, ""), controller.signal);
        setItems(r.suggestions);
        setOpen(r.suggestions.length > 0 && document.activeElement === input.current); // never pop open on mount or after navigation
        setActive(-1);
        setError(false);
      } catch (e) {
        if ((e as DOMException).name !== "AbortError") { setItems([]); setError(true); }
      }
    }, 80);
    return () => { window.clearTimeout(timer); controller.abort(); };
  }, [value]);

  const choose = (s: string) => {
    suppress.current = true;
    onChange(s);
    setOpen(false);
    onSubmit(s);
  };

  const onKey = (e: KeyboardEvent<HTMLInputElement>) => {
    if (e.key === "ArrowDown" && items.length) { e.preventDefault(); setOpen(true); setActive((a) => (a + 1) % items.length); }
    else if (e.key === "ArrowUp" && items.length) { e.preventDefault(); setActive((a) => (a <= 0 ? items.length - 1 : a - 1)); }
    else if (e.key === "Escape") { setOpen(false); setActive(-1); }
    else if (e.key === "Enter" && open && active >= 0) { e.preventDefault(); choose(items[active]); }
  };

  const typed = value.replace(/^\s+/, "").toLowerCase();
  return (
    <form
      className={`searchbar ${large ? "large" : ""} ${loading ? "is-loading" : ""}`}
      role="search"
      onSubmit={(e) => { e.preventDefault(); setOpen(false); if (value.trim()) onSubmit(value.trim()); }}
    >
      <label className="sr-only" htmlFor={`${listId}-in`}>Search the archive</label>
      <input
        id={`${listId}-in`}
        ref={input}
        type="search"
        value={value}
        autoFocus={autoFocus}
        autoComplete="off"
        spellCheck={false}
        maxLength={200}
        placeholder={placeholder}
        role="combobox"
        aria-expanded={open}
        aria-controls={listId}
        aria-autocomplete="list"
        aria-activedescendant={active >= 0 ? `${listId}-${active}` : undefined}
        onChange={(e) => onChange(e.target.value)}
        onKeyDown={onKey}
        onFocus={() => items.length && setOpen(true)}
        onBlur={() => window.setTimeout(() => setOpen(false), 120)}
      />
      <button type="submit" className="searchbar-btn" aria-label="Search">
        <SearchIcon />
      </button>
      <ul id={listId} role="listbox" className={`suggestions ${open && items.length ? "show" : ""}`} aria-label="Suggestions">
        {items.map((s, i) => (
          <li
            key={s}
            id={`${listId}-${i}`}
            role="option"
            aria-selected={i === active}
            className={i === active ? "active" : ""}
            onMouseDown={(e) => { e.preventDefault(); choose(s); }}
            onMouseEnter={() => setActive(i)}
          >
            {s.toLowerCase().startsWith(typed) ? (<><strong>{s.slice(0, typed.length)}</strong>{s.slice(typed.length)}</>) : s}
          </li>
        ))}
      </ul>
      {error && <span className="sr-only" role="status">Suggestions are unavailable</span>}
    </form>
  );
}

export default memo(SearchBar);
