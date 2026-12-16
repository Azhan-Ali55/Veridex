"use strict";

// VERIDEX CONFIGURATION
// Leave this empty if the frontend and archive API share a server.
// For a separate backend, set its base URL here, for example "http://localhost:8000".
const API_BASE_URL = "";
const BASE = API_BASE_URL.trim().replace(/\/+$/, "");
const PAGE_SIZE = 10;

// Apply the saved theme before the first paint, including when opened from disk.
try {
  if (localStorage.getItem("veridex-theme") === "light") {
    document.documentElement.dataset.theme = "light";
  }
} catch { /* Storage can be disabled in private browsing. */ }

document.addEventListener("DOMContentLoaded", init, { once: true });

// Archive API ----------------------------------------------------------------

class ApiError extends Error {
  constructor(message, status) {
    super(message);
    this.status = status;
  }
}

function describe(detail) {
  if (typeof detail === "string") return detail;
  if (Array.isArray(detail)) {
    // FastAPI validation errors: [{loc: [...], msg: "..."}]
    return detail.map((d) => `${(d.loc ?? []).slice(1).join(".")}: ${d.msg}`).join("; ");
  }
  return "Unexpected error";
}

async function request(path, init = {}) {
  if (location.protocol === 'file:' && !BASE) {
    throw new ApiError("Open Veridex on your archive server to use this feature.", 0);
  }
  let response;
  try {
    response = await fetch(BASE + path, init);
  } catch (error) {
    if (error.name === "AbortError") throw error;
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
  try {
    return await response.json();
  } catch (error) {
    if (error.name === "AbortError") throw error;
    throw new ApiError("The archive API did not return JSON. Check API_BASE_URL in script.js.", response.status);
  }
}

function query(params) {
  const q = new URLSearchParams();
  for (const [k, v] of Object.entries(params)) if (v !== undefined && v !== "") q.set(k, String(v));
  return q.toString();
}

const filterParams = (f) => ({ agency: f.agency, type: f.type, date_from: f.from, date_to: f.to });

const api = {
  search: (q, mode, f, offset, limit, signal) =>
    request(`/${mode === "semantic" ? "semantic" : "search"}?${query({ q, ...filterParams(f), offset, limit })}`, { signal }),
  browse: (f, sort, offset, limit, signal) =>
    request(`/browse?${query({ ...filterParams(f), sort, offset, limit })}`, { signal }),
  autocomplete: (q, signal) =>
    request(`/autocomplete?${query({ q })}`, { signal }),
  facets: (signal) => request("/facets", { signal }),
  stats: (signal) => request("/stats", { signal }),
  addDocument: (doc) =>
    request("/documents", { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(doc) }),
  addText: (text) =>
    request("/documents/text", { method: "POST", headers: { "Content-Type": "text/plain; charset=utf-8" }, body: text }),
  uploadJson: (text) =>
    request("/documents/upload", { method: "POST", headers: { "Content-Type": "application/json" }, body: text }),
};

// DOM helpers ----------------------------------------------------------------

const $ = (selector, root = document) => root.querySelector(selector);
const $$ = (selector, root = document) => Array.from(root.querySelectorAll(selector));
const copyTemplate = id => document.getElementById(id).content.cloneNode(true);
const number = value => Number(value).toLocaleString();

function element(tag, className, text) {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined) node.textContent = text;
  return node;
}

function button(text, className, action) {
  const node = element("button", className, text);
  node.type = "button";
  node.onclick = action;
  return node;
}

function link(text, href) {
  const a = element("a", "", text);
  a.href = href;
  return a;
}

function loader(label) {
  const block = copyTemplate("loader-template");
  if (label) $(".loader span:last-child", block).textContent = label;
  return block;
}

function notify(success, message) {
  const list = $(".toasts");
  if (list.children.length > 3) list.firstElementChild.remove();
  const toast = element("div", "toast " + (success ? "toast-success" : "toast-error"), message);
  toast.setAttribute("role", success ? "status" : "alert");
  const close = button("×", "toast-x", () => toast.remove());
  close.setAttribute("aria-label", "Dismiss");
  toast.append(close);
  list.append(toast);
  setTimeout(() => toast.remove(), success ? 4500 : 8000);
}

// Navigation, themes and page lifetime ---------------------------------------

const routes = {
  __proto__: null,
  "/":         ["home", "Veridex — Federal Register Archive"],
  "/search":   ["results", "Search · Veridex"],
  "/semantic": ["results", "Semantic search · Veridex"],
  "/browse":   ["browse", "Browse · Veridex"],
  "/add":      ["add", "Add documents · Veridex"],
  "/about":    ["about", "About · Veridex"]
};
let current = { path: "", view: "", params: {} };
let paperScene, paused = false, resultsRequest, archiveRequest;
let archive = { stats: null, facets: null };
let homeSearch, resultsSearch, closeMenu;

function href(path, params = {}) {
  const suffix = query(params);
  return "#" + path + (suffix ? "?" + suffix : "");
}

function navigate(path, params) {
  const next = href(path, params);
  if (location.hash === next) showPage();
  else location.hash = next;
}

function updateTheme(theme) {
  document.documentElement.dataset.theme = theme;
  const dark = theme === "dark";
  $('meta[name="theme-color"]').content = dark ? "#0c111d" : "#f4eddd";
  $(".theme-toggle").setAttribute("aria-label", "Switch to " + (dark ? "light" : "dark") + " theme");
  try { localStorage.setItem("veridex-theme", theme); } catch { /* Optional storage. */ }
}

function setupNavigation() {
  const header = $(".site-header"), nav = $("#main-nav"), menu = $(".menu-toggle");
  updateTheme(document.documentElement.dataset.theme);
  $(".theme-toggle").onclick = () => updateTheme(document.documentElement.dataset.theme === "dark" ? "light" : "dark");
  $(".skip").onclick = event => {
    event.preventDefault();
    $("#main").focus();
  };
  closeMenu = () => {
    nav.classList.remove("open");
    menu.setAttribute("aria-expanded", "false");
  };
  menu.onclick = () => {
    if (nav.classList.contains("open")) return closeMenu();
    nav.classList.add("open");
    menu.setAttribute("aria-expanded", "true");
    $("a:not([hidden])", nav).focus({ preventScroll: true });
  };
  header.addEventListener("click", event => {
    if (event.target.closest("a")) closeMenu();
  });
  for (const kind of ["pointerdown", "focusin"]) {
    document.addEventListener(kind, event => {
      if (!header.contains(event.target)) closeMenu();
    });
  }
  document.addEventListener("keydown", event => {
    if (event.key === "Escape" && nav.classList.contains("open")) {
      closeMenu();
      menu.focus();
    }
  });
}

function showPage() {
  const [path, search = ""] = (location.hash.slice(1) || "/").split("?");
  const [view, title] = routes[path] || ["missing", "Page not found · Veridex"];
  const previous = current;
  const params = Object.fromEntries(new URLSearchParams(search));
  current = { path, view, params };
  closeMenu();
  resultsRequest?.abort();
  homeSearch.dismiss();
  resultsSearch.dismiss();
  if (previous.view !== view) {
    paperScene?.destroy();
    paperScene = null;
    for (const section of $$("#main > section")) section.hidden = section.id !== view;
    document.documentElement.classList.toggle("on-home", view === "home");
    $(".site-header").classList.toggle("home-header", view === "home");
    for (const link of $$("[data-search-link]")) link.hidden = view === "home";
    $(".site-footer").hidden = view === "home";
    if (previous.view) {
      $("#main").focus({ preventScroll: true });
      if (view !== "home") window.scrollTo({ top: 0, behavior: "instant" });
    }
  }
  document.title = title;
  for (const item of $$("#main-nav a")) {
    if (item.hash === "#" + path) item.setAttribute("aria-current", "page");
    else item.removeAttribute("aria-current");
  }
  if (view === "home" && !paperScene) {
    paperScene = startPaperScene($(".paper-field"), $(".architecture"));
    paperScene.pause(paused);
  }
  if (view === "results") {
    resultsSearch.restore(params, path === "/semantic" ? "semantic" : "keyword",
      previous.view !== view || previous.params.q !== params.q);
    loadResults();
  }
  if (view === "browse") {
    syncBrowse();
    loadResults();
  }
}

async function refreshArchive() {
  archiveRequest?.abort();
  const controller = archiveRequest = new AbortController();
  const status = $(".archive-status");
  status.hidden = true;
  status.replaceChildren();
  if (!BASE && location.protocol === "file:") {
    status.textContent = "Agency and category lists require a connection to the archive.";
    status.hidden = false;
    return;
  }
  try {
    const [stats, facets] = await Promise.all([api.stats(controller.signal), api.facets(controller.signal)]);
    if (controller.signal.aborted) return;
    archive = { stats, facets };
    if (stats.fullDataset === false) {
      status.textContent = "Development index · " + number(stats.archiveDocuments) +
        " of at least " + number(stats.minDocuments) + " documents";
      status.hidden = false;
    }
    const years = facets.dateMin && facets.dateMax ?
      " (" + facets.dateMin.slice(0, 4) + "–" + facets.dateMax.slice(0, 4) + ")" : "";
    const counts = $("#archive-counts");
    counts.textContent = "The index covers " + number(stats.documents) + " documents from " +
      number(facets.agencies.length) + " agencies" + years + " and contains " + number(stats.words) + " indexed words.";
    counts.hidden = false;
    homeSearch.refresh();
    resultsSearch.refresh();
    fillBrowse();
    if (current.view === "browse") syncBrowse();
    updateSemantics();
  } catch (error) {
    if (controller.signal.aborted) return;
    status.replaceChildren("Archive unavailable ", button("Retry", "", refreshArchive));
    status.hidden = false;
  }
}

// Autocomplete ---------------------------------------------------------------

function setupSuggestions(form, submit) {
  const input = $("input", form), list = $(".suggestions", form), status = $('[role="status"]', form);
  let timer, controller, active = -1;
  function close() {
    active = -1;
    list.classList.remove("show");
    input.setAttribute("aria-expanded", "false");
    input.removeAttribute("aria-activedescendant");
    for (const option of list.children) {
      option.classList.remove("active");
      option.setAttribute("aria-selected", "false");
    }
  }
  function cancel() {
    clearTimeout(timer);
    controller?.abort();
    list.replaceChildren();
    close();
  }
  function open() {
    if (list.children.length && document.activeElement === input) {
      list.classList.add("show");
      input.setAttribute("aria-expanded", "true");
    }
  }
  function choose(text) {
    input.value = text;
    cancel();
    // An empty homepage search opens the selected search route directly.
    if (text.trim() || form.classList.contains("large")) submit(text.trim());
  }
  function highlight(index) {
    active = index;
    Array.from(list.children).forEach((option, i) => {
      option.classList.toggle("active", i === index);
      option.setAttribute("aria-selected", String(i === index));
    });
    input.setAttribute("aria-activedescendant", list.children[index].id);
  }
  input.oninput = () => {
    cancel();
    status.textContent = "";
    const typed = input.value.trimStart();
    if (!typed || /[^a-z0-9 ]/i.test(typed)) return;
    const request = controller = new AbortController();
    timer = setTimeout(async () => {
      try {
        const { suggestions } = await api.autocomplete(typed, request.signal);
        if (request.signal.aborted) return;
        suggestions.forEach((text, i) => {
          const option = element("li");
          option.setAttribute("role", "option");
          option.setAttribute("aria-selected", "false");
          option.id = list.id + "-" + i;
          if (text.toLowerCase().startsWith(typed.toLowerCase())) {
            option.append(element("strong", "", text.slice(0, typed.length)), text.slice(typed.length));
          } else option.textContent = text;
          option.onmousedown = event => event.preventDefault();
          option.onmouseenter = () => highlight(i);
          option.onclick = () => choose(text);
          list.append(option);
        });
        open();
      } catch (error) {
        if (!request.signal.aborted) status.textContent = "Suggestions are unavailable";
      }
    }, 80);
  };
  input.onfocus = open;
  input.onblur = () => setTimeout(() => { if (document.activeElement !== input) close(); }, 120);
  input.onkeydown = event => {
    const length = list.children.length;
    if (event.key === "Escape") close();
    if (!length) return;
    if (["ArrowDown", "ArrowUp"].includes(event.key)) {
      event.preventDefault();
      open();
      highlight(event.key === "ArrowDown" ? (active + 1) % length : active <= 0 ? length - 1 : active - 1);
      const selected = list.children[active];
      if (form.classList.contains("large")) {
        // Only the suggestion list moves when navigating with the keyboard.
        const top = selected.offsetTop, bottom = top + selected.offsetHeight;
        if (top < list.scrollTop) list.scrollTop = top;
        if (bottom > list.scrollTop + list.clientHeight) list.scrollTop = bottom - list.clientHeight;
      } else selected.scrollIntoView({ block: "nearest" });
    } else if (event.key === "Enter" && active >= 0 && list.classList.contains("show")) {
      event.preventDefault();
      choose(list.children[active].textContent);
    }
  };
  form.onsubmit = event => {
    event.preventDefault();
    choose(input.value);
  };
  return cancel;
}

// Shared keyword / semantic mode and filters --------------------------------

function setupSearch(id) {
  const root = document.getElementById(id), home = id === "home";
  const panel = $(home ? "#home-filters" : "#results-filters", root);
  const fields = home ? $(".filter-fields", panel) : panel;
  fields.append(copyTemplate("filter-template"));
  const input = $(".searchbar input", root), modes = $$(".seg button", root);
  const toggle = $(".filter-toggle", root);
  const reset = $(home ? "[data-clear-all]" : "[data-reset]", panel);
  const from = $('[name="from"]', panel), to = $('[name="to"]', panel);
  const find = $(".pop-find", panel);
  let mode = "keyword", filters = {}, popup;
  const go = q => navigate(mode === "semantic" ? "/semantic" : "/search", { q, ...filters });
  const cancel = setupSuggestions($(".searchbar", root), go);

  function closePopup(restoreFocus = false) {
    if (!popup) return;
    const trigger = $(".pill", popup);
    trigger.setAttribute("aria-expanded", "false");
    $("svg", trigger).classList.remove("flip");
    $(".pop-panel", popup).hidden = true;
    popup = null;
    if (restoreFocus) trigger.focus();
  }
  if (home) {
    // Keep controls and the scene fixed behind a native, keyboard-accessible dialog.
    $("[data-reset]", fields).remove();
    $("[data-done]", fields).remove();
    $("[data-clear]", fields).textContent = "Clear dates";
    toggle.onclick = () => {
      cancel();
      panel.showModal();
      paperScene?.pause(true);
    };
    for (const control of $$("[data-close]", panel)) control.onclick = () => panel.close();
    panel.onclick = event => { if (event.target === panel) panel.close(); };
    panel.onclose = () => {
      closePopup();
      paperScene?.pause(paused);
    };
  }

  function apply(patch) {
    filters = patch ? { ...filters, ...patch } : {};
    refresh();
    if (!home) go(current.params.q);
  }
  function showOptions(key, options) {
    const list = $('.pop[data-key="' + key + '"] .pop-list', panel);
    list.replaceChildren();
    function add(name, value, count) {
      const row = element("li");
      const option = button("", "", () => {
        closePopup(true);
        apply({ [key]: value });
      });
      option.append(element("span", "", name));
      if (count !== undefined) option.append(element("em", "", number(count)));
      row.append(option);
      list.append(row);
    }
    if (filters[key]) add(key === "agency" ? "Any agency" : "Any category", "");
    for (const item of options) add(item.name, item.name, item.count);
    if (!options.length) {
      const message = archive.facets ? "No matches" : "Connect to the archive to load these filters.";
      list.append(element("li", "pop-empty", message));
    }
  }
  function listAgencies() {
    const term = find.value.toLowerCase();
    showOptions("agency", (archive.facets?.agencies || []).filter(a => a.name.toLowerCase().includes(term)).slice(0, 60));
  }
  function refresh() {
    const date = filters.from || filters.to ? (filters.from || "…") + " – " + (filters.to || "…") : "";
    const agency = filters.agency || "";
    const labels = {
      agency: agency.length > 26 ? agency.slice(0, 25) + "…" : agency || "Agencies",
      date: date || "Date", type: filters.type || "Categories"
    };
    const count = [agency, date, filters.type].filter(Boolean).length;
    if (home) reset.disabled = !count;
    else reset.classList.toggle("on", !count);
    if (home) {
      const badge = $("span", toggle);
      badge.hidden = !count;
      badge.textContent = String(count);
    }
    for (const pop of $$(".pop", panel)) {
      const key = pop.dataset.key;
      $(".pill span", pop).textContent = labels[key];
      $(".pill", pop).classList.toggle("on", Boolean(key === "date" ? date : filters[key]));
    }
    for (const radio of modes) {
      const selected = radio.dataset.mode === mode;
      radio.setAttribute("aria-checked", String(selected));
      radio.tabIndex = selected ? 0 : -1;
      radio.classList.toggle("on", selected);
    }
    from.value = filters.from || "";
    to.value = filters.to || "";
    from.min = archive.facets?.dateMin || "";
    from.max = to.value || archive.facets?.dateMax || "";
    to.min = from.value || archive.facets?.dateMin || "";
    to.max = archive.facets?.dateMax || "";
    if (popup?.dataset.key === "agency") listAgencies();
    if (popup?.dataset.key === "type") showOptions("type", archive.facets?.types || []);
  }

  for (const radio of modes) {
    radio.onclick = () => {
      mode = radio.dataset.mode;
      refresh();
      if (!home) go(current.params.q);
    };
    radio.onkeydown = event => {
      if (!["ArrowUp", "ArrowDown", "ArrowRight", "ArrowLeft"].includes(event.key)) return;
      event.preventDefault();
      const other = modes.find(item => item !== radio);
      other.focus();
      other.click();
    };
  }
  for (const pop of $$(".pop", panel)) {
    const trigger = $(".pill", pop);
    const options = $(".pop-panel", pop);
    options.id = id + "-" + pop.dataset.key + "-options";
    trigger.setAttribute("aria-controls", options.id);
    trigger.onclick = () => {
      const wasOpen = popup === pop;
      closePopup();
      if (wasOpen) return;
      popup = pop;
      trigger.setAttribute("aria-expanded", "true");
      $("svg", trigger).classList.add("flip");
      options.hidden = false;
      find.value = "";
      refresh();
      if (home) {
        const body = $(".filter-body", panel);
        const offset = pop.getBoundingClientRect().top - body.getBoundingClientRect().top;
        body.scrollTop += offset - 5;
      }
      if (pop.dataset.key === "agency") find.focus({ preventScroll: true });
    };
  }
  find.oninput = listAgencies;
  reset.onclick = () => { closePopup(); apply(null); };
  from.onchange = to.onchange = () => {
    if (from.reportValidity() && to.reportValidity()) apply({ from: from.value, to: to.value });
  };
  $("[data-clear]", panel).onclick = () => { closePopup(true); apply({ from: "", to: "" }); };
  if (!home) {
    $("[data-done]", panel).onclick = () => closePopup(true);
    document.addEventListener("pointerdown", event => {
      if (popup && !popup.contains(event.target)) closePopup();
    });
  }
  root.addEventListener("keydown", event => {
    if (event.key !== "Escape") return;
    if (popup) {
      event.preventDefault();
      closePopup(true);
    }
  });
  refresh();
  return {
    refresh,
    dismiss() {
      closePopup();
      cancel();
      if (home && panel.open) panel.close();
    },
    restore(params, nextMode, updateText) {
      mode = nextMode;
      if (updateText) input.value = params.q || "";
      const { agency, type, from, to } = params;
      filters = { agency, type, from, to };
      refresh();
    }
  };
}

// Browsing, result cards and pagination --------------------------------------

function fillBrowse() {
  const { agencies, types, years } = archive.facets;
  function options(key, entries, field) {
    const select = $('#browse select[name="' + key + '"]');
    select.length = 1;
    for (const item of entries) {
      const value = item[field];
      select.add(new Option(value + " (" + number(item.count) + ")", value));
    }
  }
  options("agency", agencies.slice(0, 300), "name");
  options("type", types, "name");
  options("year", [...years].reverse(), "year");
}

function syncBrowse() {
  for (const select of $$("#browse select")) {
    select.value = current.params[select.name] || select.options[0].value;
  }
}

function browseFilters(params) {
  const { agency, type, year } = params;
  return { agency, type, from: year && year + "-01-01", to: year && year + "-12-31" };
}

function setupBrowse() {
  for (const select of $$("#browse select")) {
    select.onchange = () => navigate("/browse", { ...current.params, [select.name]: select.value, page: undefined });
  }
  $("#browse form").onsubmit = event => {
    event.preventDefault();
    const q = $("#within").value.trim();
    if (q) navigate("/search", { q, ...browseFilters(current.params) });
  };
}

function updateSemantics() {
  const box = $(".semantic");
  box.hidden = current.path !== "/semantic";
  const status = $(".semantic-description", box);
  const unavailable = archive.stats?.semantic === false;
  status.classList.toggle("bad", unavailable);
  status.textContent = unavailable ?
    "is not available on this server (no semantic_neighbors.tsv)." :
    "matches documents that contain each query word or a closely related word (pre-trained GloVe vectors, cosine similarity). Related words count less than the word you typed.";
}

function relatedTerms(data) {
  const list = $(".expansions");
  list.replaceChildren();
  $(".semantic .note").hidden = !data.relaxed;
  const terms = [...(data.terms || [])];
  for (const expansion of data.expansions || []) {
    if (!expansion.related.length) continue;
    const item = element("li");
    item.append(element("b", "", expansion.word), " → ");
    for (const related of expansion.related) {
      terms.push(related.word);
      const chip = element("span", "chip static", related.word);
      chip.title = "Similarity " + related.similarity.toFixed(2);
      item.append(chip);
    }
    list.append(item);
  }
  list.hidden = !list.children.length;
  return terms;
}

function highlightText(target, text, pattern) {
  if (!pattern) { target.textContent = text; return; }
  const parts = text.split(pattern);
  parts.forEach((part, index) => target.append(index % 2 ? element("mark", "", part) : part));
}

function publicLink(url) {
  try { return ["https:", "http:"].includes(new URL(url).protocol); }
  catch { return false; }
}

function resultCard(doc, index, pattern, showScore) {
  const card = copyTemplate("result-template");
  $(".result", card).style.animationDelay = Math.min(index, 8) * 35 + "ms";
  const title = $(".result-title", card);
  if (publicLink(doc.url)) {
    const anchor = link("", doc.url);
    anchor.target = "_blank";
    anchor.rel = "noopener noreferrer";
    highlightText(anchor, doc.title, pattern);
    anchor.append(" ", copyTemplate("external-link"));
    title.append(anchor);
  } else highlightText(title, doc.title, pattern);
  const meta = $(".meta", card);
  if (doc.dateText) {
    const time = element("time");
    time.dateTime = doc.dateText;
    time.textContent = new Date(doc.dateText + "T00:00:00Z").toLocaleDateString("en-US", {
      year: "numeric", month: "short", day: "numeric", timeZone: "UTC"
    });
    meta.append(time);
  }
  meta.append(element("span", "badge", doc.type));
  const agencies = doc.agencies || [];
  for (const agency of agencies.slice(0, 2)) meta.append(element("span", "agency", agency));
  if (agencies.length > 2) {
    const more = element("span", "agency more", "+" + (agencies.length - 2));
    more.title = agencies.slice(2).join(", ");
    meta.append(more);
  }
  if (doc.added) meta.append(element("span", "badge added", "Added"));
  const body = $(".result-body", card);
  highlightText(body, doc.abstract || doc.snippet || "", pattern);
  body.hidden = !body.textContent;
  const foot = $(".result-foot", card);
  if (doc.documentNumber) foot.append(element("span", "", "No. " + doc.documentNumber));
  if (showScore && typeof doc.score === "number") {
    const score = element("span", "", "Relevance " + doc.score.toFixed(2));
    score.title = "BM25 + proximity + metadata score";
    foot.append(score);
  }
  if (doc.url) {
    const url = element("span", "url", doc.url.replace(/^https?:\/\//i, ""));
    url.title = doc.url;
    foot.append(url);
  }
  return card;
}

function paginate(output, total, page) {
  const pages = Math.ceil(Math.min(total, 1000) / PAGE_SIZE);
  if (pages <= 1) return;
  const nav = element("nav", "pagination");
  nav.setAttribute("aria-label", "Pagination");
  function addPage(n, text) {
    const item = button(text || n, n === page ? "current" : "", () => {
      navigate(current.path, { ...current.params, page: n });
      window.scrollTo({ top: 0 });
    });
    if (n === page) item.setAttribute("aria-current", "page");
    if (!text) item.setAttribute("aria-label", "Page " + n);
    item.disabled = n < 1 || n > pages;
    nav.append(item);
  }
  addPage(page - 1, "‹ Previous");
  let last = 0;
  for (let n = 1; n <= pages; n++) {
    if (n !== 1 && n !== pages && Math.abs(n - page) > 1) continue;
    if (n > last + 1) nav.append(element("span", "gap", "…"));
    addPage(n);
    last = n;
  }
  addPage(page + 1, "Next ›");
  output.append(nav);
}

function renderResults(output, data, page, browse) {
  const summary = element("p", "summary");
  summary.append(element("strong", "", number(data.total)));
  if (browse) summary.append(" documents · " + Math.round(data.ms) + " ms");
  else {
    const elapsed = data.ms < 10 ? data.ms.toFixed(1) : Math.round(data.ms);
    summary.append((data.total === 1 ? " result" : " results") + " for “" + data.query + "” · " +
      elapsed + " ms · " + (data.mode === "semantic" ? "semantic" : "all words") + " match");
    if (data.total > 1000) summary.append(" · showing the top 1,000");
  }
  output.replaceChildren(summary);
  if (data.missing?.length) {
    const warning = element("p", "banner warn", "No document contains ");
    warning.append(element("b", "", data.missing.join(", ")), ". ");
    if (current.path === "/search") {
      warning.append("Every word must match. Check the spelling or ",
        link("try semantic search", href("/semantic", { ...current.params, page: undefined })), ".");
    }
    output.append(warning);
  } else if (!data.total) {
    output.append(element("p", "empty", browse ? "No documents match these filters." :
      "No document contains all of these words. Try fewer words or remove a filter."));
  }
  const words = browse ? [] : relatedTerms(data).filter(Boolean);
  const escape = text => text.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");
  const pattern = words.length ? new RegExp("(" + words.map(escape).join("|") + ")", "gi") : null;
  const list = element("div", "result-list");
  data.results.forEach((doc, index) => list.append(resultCard(doc, index, pattern, !browse)));
  output.append(list);
  paginate(output, data.total, page);
}

async function loadResults() {
  resultsRequest?.abort();
  const controller = resultsRequest = new AbortController();
  const { path, view, params } = current;
  const browse = view === "browse";
  const output = $(".output", document.getElementById(view));
  const page = Math.min(100, Math.max(1, parseInt(params.page, 10) || 1));
  const mode = path === "/semantic" ? "semantic" : "keyword";
  const offset = (page - 1) * PAGE_SIZE;
  updateSemantics();
  relatedTerms({});
  const form = $("#results .searchbar");
  form.classList.remove("is-loading");
  if (!browse && !params.q) {
    output.replaceChildren(element("p", "empty", mode === "keyword" ?
      "Type a query above to search the archive. Every word you type must appear in a result." :
      "Type a query above to search the archive."));
    return;
  }
  output.replaceChildren(loader(browse ? "Loading documents…" : ""));
  form.classList.toggle("is-loading", !browse);
  try {
    const data = browse ?
      await api.browse(browseFilters(params), params.sort || "date_desc", offset, PAGE_SIZE, controller.signal) :
      await api.search(params.q, mode, params, offset, PAGE_SIZE, controller.signal);
    if (!controller.signal.aborted) renderResults(output, data, page, browse);
  } catch (error) {
    if (controller.signal.aborted) return;
    const message = element("div", "banner error", error.message + " ");
    message.setAttribute("role", "alert");
    message.append(button("Try again", "link-btn", loadResults));
    output.replaceChildren(message);
  } finally {
    if (!controller.signal.aborted) form.classList.remove("is-loading");
  }
}

// Adding documents -----------------------------------------------------------

function parseDocuments(text) {
  try {
    const value = JSON.parse(text);
    return Array.isArray(value) ? value : [value];
  } catch {
    return text.split(/\r?\n/).filter(line => line.trim()).map(line => JSON.parse(line));
  }
}

function setupDocuments() {
  const tabs = $$("#add [role=tab]");
  const status = $("#upload-status");
  const json = $("#json-form"), text = $("#text-form"), manual = $("#manual-form");
  const plain = $("#plain-text");
  let jsonText = "", busy = false;
  manual.elements.date.value = new Date().toISOString().slice(0, 10);

  function switchTab(active) {
    if (busy) return;
    for (const tab of tabs) {
      const selected = tab === active;
      tab.tabIndex = selected ? 0 : -1;
      tab.classList.toggle("on", selected);
      tab.setAttribute("aria-selected", String(selected));
      document.getElementById(tab.getAttribute("aria-controls")).hidden = !selected;
    }
    status.replaceChildren();
  }
  tabs.forEach((tab, index) => {
    tab.onclick = () => switchTab(tab);
    tab.onkeydown = event => {
      if (!["ArrowLeft", "ArrowRight"].includes(event.key)) return;
      event.preventDefault();
      const next = tabs[(index + (event.key === "ArrowRight" ? 1 : -1) + tabs.length) % tabs.length];
      next.focus();
      switchTab(next);
    };
  });

  function syncSubmit() {
    $("button", json).disabled = busy || !jsonText;
    $("button", text).disabled = busy || !plain.value.trim();
    $("button", manual).disabled = busy;
    $(".field-hint", text).hidden = !!plain.value.trim();
    for (const tab of tabs) tab.disabled = busy;
  }
  plain.oninput = syncSubmit;

  for (const form of [json, text]) {
    const drop = $(".drop", form), file = $('input[type="file"]', form);
    const message = $(".file-status", form);
    let version = 0;
    async function readFile(value) {
      if (!value || busy) return;
      const id = ++version;
      if (form === json) jsonText = "";
      syncSubmit();
      message.hidden = false;
      message.className = "file-status field-hint";
      message.textContent = "Reading file…";
      try {
        if (value.size > 50 * 1024 * 1024) throw new Error("The file is larger than 50 MB.");
        const raw = await value.text();
        if (version !== id) return;
        if (form === text) {
          plain.value = raw;
          message.hidden = true;
        } else {
          let docs;
          try { docs = parseDocuments(raw); }
          catch { throw new Error("This is not valid JSON or JSON Lines."); }
          if (!docs.length) throw new Error("The file contains no documents.");
          if (docs.length > 500) throw new Error("At most 500 documents can be uploaded at once.");
          jsonText = raw;
          message.className = "file-status field-ok";
          message.textContent = value.name + " · " + docs.length + (docs.length === 1 ? " document" : " documents") +
            " found. First title “" + (docs[0]?.title || "(no title)") + "”.";
        }
      } catch (error) {
        if (id !== version) return;
        message.className = "file-status field-error";
        message.textContent = error.message;
      }
      syncSubmit();
    }
    file.onchange = () => readFile(file.files[0]);
    drop.ondragover = event => { event.preventDefault(); drop.classList.add("over"); };
    drop.ondragleave = () => drop.classList.remove("over");
    drop.ondrop = event => {
      event.preventDefault();
      drop.classList.remove("over");
      readFile(event.dataTransfer.files[0]);
    };
  }

  function validateManual() {
    const fields = manual.elements;
    const errors = {
      title: !fields.title.value.trim(),
      date: !fields.date.value,
      url: !!fields.url.value && !publicLink(fields.url.value)
    };
    for (const [key, invalid] of Object.entries(errors)) {
      fields[key].setAttribute("aria-invalid", String(invalid));
      document.getElementById(key + "-error").hidden = !invalid;
    }
    return !Object.values(errors).some(Boolean);
  }
  manual.oninput = () => { if ($("[aria-invalid]", manual)) validateManual(); };

  async function submit(event) {
    event.preventDefault();
    const form = event.currentTarget;
    if (busy || (form === json && !jsonText) || (form === text && !plain.value.trim())) return;
    if (form === manual && !validateManual()) {
      $('[aria-invalid="true"]', manual).focus();
      return;
    }
    busy = true;
    syncSubmit();
    status.replaceChildren(loader("Indexing…"));
    try {
      let message, search, details;
      if (form === json) {
        const result = await api.uploadJson(jsonText);
        details = result.rejected.map(item => "Document " + (item.index + 1) + " — " + item.error);
        message = result.added + (result.added === 1 ? " document added" : " documents added") +
          (details.length ? ", " + details.length + " rejected" : "") + ".";
      } else {
        let result;
        if (form === text) {
          search = plain.value.trim().split("\n")[0];
          result = await api.addText(plain.value);
        } else {
          const doc = Object.fromEntries(new FormData(manual));
          doc.title = search = doc.title.trim();
          doc.agencies = doc.agencies.split(",").map(s => s.trim()).filter(Boolean);
          result = await api.addDocument(doc);
        }
        message = "“" + search.slice(0, 80) + "” indexed in " + result.ms.toFixed(1) +
          " ms (document " + result.docID + ").";
      }
      const banner = element("div", "banner ok", message);
      if (details?.length) {
        const list = element("ul");
        for (const detail of details) list.append(element("li", "", detail));
        banner.append(list);
      }
      if (search) banner.append(" ", link("Search for it", href("/search", { q: search })));
      status.replaceChildren(banner);
      notify(true, message);
      refreshArchive();
    } catch (error) {
      status.replaceChildren(element("div", "banner error", "Not added. " + error.message));
      notify(false, error.message);
    } finally {
      busy = false;
      syncSubmit();
    }
  }
  for (const form of [json, text, manual]) form.onsubmit = submit;
}

function init() {
  setupNavigation();
  homeSearch = setupSearch("home");
  resultsSearch = setupSearch("results");
  setupBrowse();
  setupDocuments();
  const motion = $(".motion-control");
  motion.onclick = () => {
    paused = !paused;
    paperScene?.pause(paused);
    motion.title = paused ? "Resume paper motion" : "Pause paper motion";
    motion.setAttribute("aria-label", motion.title);
  };
  window.addEventListener("hashchange", showPage);
  showPage();
  refreshArchive();
}

// Printed sheets, curved surfaces and spring physics --------------------------

// Original decorative copy, typeset once and shared across the moving sheets.
// This layer is entirely local and never paints text from a user's documents.
const passages = [
  "The printed record brings together notices and public documents in the order in which they were received. The date of publication appears at the head of each issue.",
  "An index to the volume follows the last entry. Readers may consult the table of contents for a list of the agencies represented in these pages.",
  "From the earliest entries, the register has served as a daily record. Its pages are arranged for reference, with a short account at the beginning of each section.",
  "The original papers are preserved in the collection. Copies are made available for inspection in the reading room and for publication in the bound edition.",
  "The following pages contain a selection of notices. Each entry is listed by subject and includes a reference to the full text of the document.",
];
const printTitles = ["The Public Record", "Federal Register", "Notices", "The Archive"];

function printPage(edition) {
  const page = document.createElement("canvas");
  const w = page.width = 360, h = page.height = 510;
  const pen = page.getContext("2d");
  let seed = 298 + edition;
  const random = () => ((seed = Math.imul(1664525, seed) + 1013904223 >>> 0) / 4294967296);

  // Irregular pulp and fibres in the paper stock.
  const color = [[255, 250, 236], [245, 229, 195], [255, 254, 248], [246, 235, 214]][edition];
  const pixels = pen.createImageData(w, h);
  for (let i = 0; i < pixels.data.length; i += 4) {
    const tint = (random() + random() - 1.15) * 29;
    pixels.data[i] = color[0] + tint;
    pixels.data[i + 1] = color[1] + tint;
    pixels.data[i + 2] = color[2] + tint;
    pixels.data[i + 3] = 255;
  }
  pen.putImageData(pixels, 0, 0);
  pen.strokeStyle = "#88643320";
  pen.beginPath();
  for (let i = 0; i < 1400; i++) {
    const x = random() * w, y = random() * h;
    pen.moveTo(x, y);
    pen.lineTo(x + random() * 4 - 2, y + random() * 5 - 2);
  }
  pen.stroke();

  const ink = "#493824";
  pen.fillStyle = ink;
  pen.textAlign = "center";
  pen.font = "small-caps 13px Georgia, serif";
  pen.fillText("F E D E R A L   R E G I S T E R", w / 2, 34);
  pen.fillRect(32, 44, w - 64, 1.4);
  pen.fillText(String(edition * 17 + 9), w / 2, 487);
  const titled = edition !== 1;
  if (titled) {
    pen.font = "bold 23px Georgia, serif";
    pen.fillText(printTitles[edition], w / 2, 85);
  }
  pen.textAlign = "left";
  pen.fillStyle = "#473625dd";
  const columns = edition === 2 ? 2 : 1;
  const width = columns === 1 ? 286 : 134;
  const step = columns === 1 ? 15 : 12;
  pen.font = columns === 1 ? "13px Georgia, serif" : "10px Georgia, serif";
  for (let col = 0; col < columns; col++) {
    let y = titled ? 117 : 73;
    const x = 37 + col * 152;
    const end = edition % 2 ? 460 : 413;
    for (let p = 0; y < end; p++) {
      let indent = 16, line = "";
      for (const word of passages[(edition + p + col) % passages.length].split(" ")) {
        if (pen.measureText(line + word).width > width - indent) {
          pen.fillText(line.trimEnd(), x + indent, y, width - indent);
          indent = 0;
          line = "";
          y += step;
        }
        if (y > end) break;
        line += word + " ";
      }
      if (y <= end) pen.fillText(line, x + indent, y, width);
      y += step * 1.55;
    }
  }
  // A few pen strokes in the lower margin and a faint proofreader's mark.
  if (edition % 2 === 0) {
    pen.lineWidth = 2.5;
    pen.strokeStyle = "#27394acd";
    pen.stroke(new Path2D("M196 456Q218 420 222 428T205 454Q238 432 230 449C217 468 244 432 241 446S276 418 270 431S249 461 267 447Q287 428 277 446T305 438M193 463Q250 448 313 451"));
    pen.lineWidth = 1.6;
    pen.strokeStyle = "#8740259c";
    pen.stroke(new Path2D("M30 171q-7 24-1 54m3 2-6 5M43 166q57 3 106 0"));
  }
  const curl = pen.createLinearGradient(0, 0, w, 0);
  curl.addColorStop(0, "#5a392735");
  curl.addColorStop(.06, "#5438200a");
  curl.addColorStop(.32, "#67492d00");
  curl.addColorStop(.9, "#714e2d0c");
  curl.addColorStop(1, "#5a392726");
  pen.fillStyle = curl;
  pen.fillRect(0, 0, w, h);
  return page;
}

// Coordinates are measured in page widths. Integrating the tangent along the
// spine keeps the paper's length constant as the two loose ends turn in the air.
const ROWS = 24;
const STEP = (510 / 360) / ROWS;
const { sin, cos } = Math;
const row = () => ({ x: 0, y: 0, z: 0, left: 0, right: 0, top: 0, bottom: 0, light: 0 });

function sheetRenderer(canvas, print) {
  const ctx = canvas.getContext("2d");
  const rows = Array.from({ length: ROWS + 1 }, row);
  return (pitch, yaw, bend, wave, twist) => {
    const unit = canvas.width / 2.2;
    const center = canvas.width / 2;
    let y = 0, z = 0;
    for (let i = 0; i <= ROWS; i++) {
      const v = i / ROWS - .5;
      // Keep each strip facing the camera even during a strong gust.
      const flex = bend * sin(v * 4.8 + wave) + .13 * sin(v * 8.9 - wave * 1.12);
      const angle = Math.max(-1.38, Math.min(1.38, pitch + flex));
      const cross = Math.max(-1.22, Math.min(1.22, yaw + twist * v));
      const r = rows[i];
      r.y = y;
      r.z = z;
      y += STEP * cos(angle);
      z += STEP * sin(angle);
      // Diffuse and grazing light from above and to the left.
      r.light = Math.min(1, .58 + .36 * cos(angle - .5) * cos(cross - .38) + .1 * sin(angle * 2));
      r.x = cross;
    }
    const mid = rows[ROWS / 2];
    const edge = new Path2D();
    for (let i = 0; i <= ROWS; i++) {
      const r = rows[i];
      const depth = sin(r.x) * .5;
      const curl = -(r.z - mid.z) * sin(yaw);
      const tilt = (r.x - yaw) * .29;
      const k = 1 - (r.z - mid.z) * .16;
      const half = cos(r.x) * .5;
      const dy = r.y - mid.y;
      // Opposing edges have independent apparent lengths under perspective.
      r.left = (curl - half) / (k + .16 * depth);
      r.right = (curl + half) / (k - .16 * depth);
      r.top = (dy + tilt) / (k + .16 * depth);
      r.bottom = (dy - tilt) / (k - .16 * depth);
      edge.lineTo(r.left, r.top);
    }
    // Slightly raised free corners, with a flatter edge near the binding.
    const first = rows[0], last = rows[ROWS];
    const bow = .074 * sin(yaw * 2 + wave);
    edge.quadraticCurveTo(
      (last.left + last.right) / 2, (last.top + last.bottom) / 2 - bow, last.right, last.bottom,
    );
    for (let i = ROWS - 1; i >= 0; i--) edge.lineTo(rows[i].right, rows[i].bottom);
    edge.quadraticCurveTo(
      (first.left + first.right) / 2, (first.top + first.bottom) / 2 + bow, first.left, first.top,
    );
    edge.closePath();

    ctx.resetTransform();
    ctx.clearRect(0, 0, canvas.width, canvas.height);
    ctx.setTransform(unit, 0, 0, unit, center, center);
    ctx.save();
    // A recessed, warm edge underneath the brighter cut face.
    ctx.translate(.003, .009);
    ctx.fillStyle = "#9e825e";
    ctx.fill(edge);
    ctx.restore();
    ctx.save();
    ctx.fillStyle = "#efe3cc";
    ctx.fill(edge);
    ctx.clip(edge);
    const strip = print.height / ROWS;
    for (let i = 0; i < ROWS; i++) {
      const a = rows[i], b = rows[i + 1];
      const dx = ((b.left - a.left) + (b.right - a.right)) / 2;
      const dy = ((b.top - a.top) + (b.bottom - a.bottom)) / 2;
      // Map narrow strips of the printed page into the projected surface. The
      // extra bleed at each join avoids hairlines at fractional pixel ratios.
      ctx.setTransform(
        (a.right - a.left + b.right - b.left) * unit / 2,
        (a.bottom - a.top + b.bottom - b.top) * unit / 2,
        dx * unit, dy * unit,
        center + (a.left + b.left - dx) * unit / 2,
        center + (a.top + b.top - dy) * unit / 2,
      );
      ctx.drawImage(print, 0, i * strip, print.width, strip, -.01, -.09, 1.02, 1.20);
    }
    ctx.setTransform(unit, 0, 0, unit, center, center);
    const slope = (first.bottom - first.top) / (first.right - first.left);
    const start = (first.top + first.bottom) / 2;
    const length = ((last.top + last.bottom) / 2 - start) / (1 + slope * slope);
    const light = ctx.createLinearGradient(0, start, -length * slope, start + length);
    for (let i = 0; i <= ROWS; i += 2) {
      const t = Math.max(0, Math.min(1, ((rows[i].top + rows[i].bottom) / 2 - start) / (length * (1 + slope * slope))));
      light.addColorStop(t, 'rgba(50,34,21,' + (1 - rows[i].light) + ')');
    }
    ctx.fillStyle = light;
    ctx.fillRect(-1.1, -1.1, 2.2, 2.2);
    ctx.restore();
    ctx.lineWidth = .008;
    ctx.strokeStyle = "rgba(255,249,221,.72)";
    ctx.stroke(edge);
  };
}

// Relative to the centre of the original façade. The last two distant pages
// use the negative space above and below the desktop search area instead.
const layout = [
  //   x      y     width  roll  pitch  yaw   bend   depth   print
  [-.615, -.38,    .192,   -34,  -.33,  .60,   .79,   .81,     0],
  [ .47,  -.485,   .127,    36,   .54, -.56,  -.78,   .48,     1],
  [ .615,  .24,    .221,    32,   .40, -.58,   .87,   1,       2],
  [-.615,  .045,   .116,   -61,  -.60, -.60,   .8,   .42,     1],
  [-.66,   .49,    .201,    60,  -.52,  .52,  -.88,   .96,     3],
  [ .57,  -.135,   .095,   -27,  -.5,   .52,   .83,   .52,     3],
  [-.19,  -.555,   .069,    46,   .63,  .55,  -.6,   .22,     2],
  [ .213,  .587,   .085,   -38,  -.72,  .55,   .63,   .31,     0],
  [ .30,   .115,   .098,   -51,  -.82,  .26,   .72,   .26,     3],
  [ .051,  .88,    .108,    32,   .56,  .33,  -.83,   .34,     0],
];

// The four printed editions are immutable and shared on subsequent visits.
let prints;
const limit = (value, max) => Math.max(-max, Math.min(max, value));

function startPaperScene(field, subject) {
  const host = field.parentElement;
  const building = subject.querySelector("svg");
  const reduced = window.matchMedia("(prefers-reduced-motion: reduce)");
  const mouse = window.matchMedia("(hover: hover) and (pointer: fine) and (min-width: 821px) and (min-height: 541px)");
  const cursor = { x: 0, y: 0, vx: 0, vy: 0, active: false };
  const stocks = (prints ??= Array.from({ length: 4 }, (_, i) => printPage(i)));
  const sheets = layout.map(([x, y, width, roll, pitch, yaw, bend, depth, print], i) => {
    const canvas = document.createElement("canvas");
    const render = sheetRenderer(canvas, stocks[print]);
    const style = canvas.style;
    style.opacity = String(.24 + Math.sqrt(depth) * .76);
    style.filter = (depth < .45 ? "blur(1px) " : "") + "drop-shadow(2px 7px 6px rgba(7,9,13,.26))";
    field.append(canvas);
    return {
      canvas, render, x, y, width, roll, pitch, yaw, bend, depth,
      phase: 1.9 + i * 2.39996, rate: .52 + ((i * 17) % 11) * .035,
      baseX: 0, baseY: 0, size: 0, lastPaint: -1,
      dx: 0, dy: 0, vx: 0, vy: 0, gust: 0,
    };
  });
  let count = 0, mobile = false, paused = false, visible = true;
  let time = 0, last = 0, frame = 0;
  let left = 0, top = 0, width = 0, height = 0;
  let viewX = 0, viewY = 0;
  const leave = () => {
    cursor.active = false;
    cursor.vx = cursor.vy = 0;
  };
  const move = (event) => {
    if (event.pointerType !== "mouse") return;
    const x = event.clientX - left, y = event.clientY - top;
    cursor.vx += cursor.active ? limit(x - cursor.x, 32) : 0;
    cursor.vy += cursor.active ? limit(y - cursor.y, 32) : 0;
    cursor.x = x;
    cursor.y = y;
    cursor.active = true;
  };

  function draw(dt) {
    // A few pixels of depth-dependent parallax, separate from local forces.
    const follow = 1 - Math.exp(-3.5 * dt);
    viewX += ((cursor.active ? .5 - cursor.x / width : 0) - viewX) * follow;
    viewY += ((cursor.active ? .5 - cursor.y / height : 0) - viewY) * follow;
    const speed = cursor.active ? Math.min(1, Math.hypot(cursor.vx, cursor.vy) / 24) : 0;
    const decay = Math.exp(-3.2 * dt);
    for (let i = 0; i < count; i++) {
      const p = sheets[i];
      const t = time * p.rate, a = p.phase;
      const travel = p.size * (mobile ? .095 : .16);
      const breezeX = travel * (sin(t + a) + .41 * cos(t * .57 - a));
      const breezeY = travel * (.9 * cos(t * 1.37 + a) + .35 * sin(t * .49 + a));
      const parallax = 10 * p.depth ** 2;
      const homeX = p.baseX + breezeX + parallax * viewX;
      const homeY = p.baseY + breezeY + parallax * viewY;
      // A damped spring follows the page's moving rest position. A passing
      // pointer also imparts a short tangential impulse, even as it departs.
      if (cursor.active || p.dx || p.dy) {
        const x = homeX + p.dx - cursor.x, y = homeY + p.dy - cursor.y;
        const distance = Math.hypot(x, y);
        const reach = 96 + p.size * 1.12;
        const falloff = cursor.active ? Math.max(0, 1 - distance / reach) ** 2 : 0;
        const force = falloff * (14 + 85 * p.depth);
        const nx = distance > 1 ? x / distance : cos(a);
        const ny = distance > 1 ? y / distance : sin(a);
        const targetX = force * (nx + limit(cursor.vx / 50, .52));
        const targetY = force * (ny + limit(cursor.vy / 50, .52));
        p.vx += (46 * (targetX - p.dx) - 10.5 * p.vx) * dt;
        p.vy += (46 * (targetY - p.dy) - 10.5 * p.vy) * dt;
        p.dx += p.vx * dt;
        p.dy += p.vy * dt;
        p.gust = Math.max(p.gust * decay, falloff * speed * p.depth);
        if (!falloff && Math.abs(p.dx) + Math.abs(p.dy) + Math.abs(p.vx) + Math.abs(p.vy) < .01) {
          p.dx = p.dy = p.vx = p.vy = p.gust = 0;
        }
      }
      const offset = Math.hypot(p.dx, p.dy);
      const z = 1 + .052 * sin(t * .87 - a) * p.depth - offset * .0015;
      const roll = p.roll + 7 * sin(t * .81 + a) + 3.5 * cos(t * 1.1 - a) + .26 * p.dx - .1 * p.dy;
      const edge = p.size * 1.1;
      p.canvas.style.transform = `translate3d(${homeX + p.dx - edge}px,${homeY + p.dy - edge}px,0) rotate(${roll}deg) scale(${z})`;

      // The compositor moves the canvases every frame. Only the small printed
      // surfaces change at a lower rate when the sheets are distant or idle.
      const fps = mobile ? 20 : offset > 1 ? 60 : 18 + p.depth * 18;
      if (time - p.lastPaint < 1 / fps) continue;
      p.lastPaint = time;
      const flutter = p.gust * sin(time * 14 + a);
      p.render(
        p.pitch + .16 * sin(1.23 * t - a) + .005 * p.dy + .2 * flutter,
        p.yaw + .18 * cos(.91 * t + a) - .005 * p.dx,
        p.bend + .14 * sin(2.4 * t + a) + .23 * flutter,
        .43 * sin(t * 1.58 + a) + .26 * cos(t * 2.21 - a) + .35 * flutter,
        .28 * sin(t * 1.3 + a) + .22 * flutter,
      );
    }
    if (cursor.active) {
      const drag = Math.exp(-13 * dt);
      cursor.vx *= drag;
      cursor.vy *= drag;
    }
  }
  function tick(now) {
    frame = requestAnimationFrame(tick);
    if (last && now - last < (mobile ? 31 : 15)) return;
    const dt = last ? Math.min((now - last) / 1000, .04) : 0;
    last = now;
    time += dt;
    draw(dt);
  }
  function sync() {
    cancelAnimationFrame(frame);
    last = 0;
    leave();
    host.removeEventListener("pointermove", move);
    if (paused || document.hidden || !visible || reduced.matches) return;
    if (mouse.matches) host.addEventListener("pointermove", move, { passive: true });
    frame = requestAnimationFrame(tick);
  }
  function measure() {
    const box = field.getBoundingClientRect(), art = building.getBoundingClientRect();
    width = box.width || 1;
    height = box.height || 1;
    left = box.left;
    top = box.top;
    mobile = box.width <= 820 || window.innerHeight <= 540;
    count = box.width <= 540 ? 5 : mobile ? 6 : box.width <= 1100 ? 7 : box.height < box.width * .4 ? 8 : 10;
    const cx = art.left - box.left + art.width / 2, cy = art.top - box.top + art.height / 2;
    const ratio = Math.max(1.3, Math.min(window.devicePixelRatio || 1, 2));
    sheets.forEach((p, i) => {
      const style = p.canvas.style;
      style.display = i < count ? "block" : "none";
      if (i >= count) return;
      const nearBuilding = i < 8;
      p.size = art.width * p.width;
      const x = nearBuilding ? cx + p.x * art.width : p.x * box.width;
      p.baseX = Math.min(box.width - p.size * .98, x);
      const y = mobile && i === 4 ? .42 : p.y;
      p.baseY = nearBuilding ? cy + y * art.height : y * box.height;
      style.width = style.height = p.size * 2.2 + "px";
      p.canvas.width = p.canvas.height = Math.ceil(p.size * 2.2 * ratio);
      p.lastPaint = -1;
    });
    leave();
    draw(0);
  }
  const resize = new ResizeObserver(measure);
  resize.observe(field);
  resize.observe(building);
  const visibility = new IntersectionObserver(([entry]) => {
    visible = entry.isIntersecting;
    sync();
  });
  visibility.observe(field);
  host.addEventListener("pointerleave", leave);
  window.addEventListener("blur", leave);
  document.addEventListener("visibilitychange", sync);
  reduced.addEventListener("change", sync);
  mouse.addEventListener("change", sync);

  return {
    pause(value) { paused = value; sync(); },
    destroy() {
      cancelAnimationFrame(frame);
      resize.disconnect();
      visibility.disconnect();
      host.removeEventListener("pointermove", move);
      host.removeEventListener("pointerleave", leave);
      window.removeEventListener("blur", leave);
      document.removeEventListener("visibilitychange", sync);
      reduced.removeEventListener("change", sync);
      mouse.removeEventListener("change", sync);
      field.replaceChildren();
    },
  };
}
