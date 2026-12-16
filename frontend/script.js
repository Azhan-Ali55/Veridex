"use strict";

// VERIDEX CONFIGURATION
// Leave this empty if the frontend and archive API share a server.
// For a separate backend, set its base URL here, for example "http://localhost:8000".
const API_BASE_URL = "";
const BASE = API_BASE_URL.trim().replace(/\/+$/, "");
const PAGE_SIZE = 10;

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
  "/":         ["home", "Veridex"],
  "/search":   ["results", "Search · Veridex"],
  "/semantic": ["results", "Semantic search · Veridex"],
  "/browse":   ["browse", "Browse · Veridex"],
  "/add":      ["add", "Add documents · Veridex"],
  "/about":    ["about", "About · Veridex"]
};
let current = { path: "", view: "", params: {} };
let paperScene, scenePending = false, paused = false, resultsRequest, archiveRequest;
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
    $(".motion-control").hidden = true;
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
  if (view === "home" && !paperScene && !scenePending) {
    scenePending = true;
    requestAnimationFrame(() => requestAnimationFrame(loadPapers));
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
  // Let the actual search run first. Home never needs archive data until Filters opens.
  if (["browse", "results", "about"].includes(view)) ensureArchive();
}

async function loadPapers() {
  try {
    if (current.view !== "home") return;
    const { startPaperScene } = await import("./papers.js");
    if (current.view !== "home" || paperScene) return;
    paperScene = await startPaperScene($(".paper-field"), $(".architecture"),
      () => current.view === "home");
    if (paperScene) {
      paperScene.pause(paused || $("#home-filters").open);
      $(".motion-control").hidden = false;
    }
  } catch (error) {
    // Decorative effects must never block searching or navigating.
    $(".motion-control").hidden = true;
    console.warn("Paper animation unavailable", error);
  } finally {
    scenePending = false;
  }
}

function ensureArchive() {
  if (!archiveRequest && !archive.facets) refreshArchive();
}

async function refreshArchive() {
  archiveRequest?.abort();
  const controller = archiveRequest = new AbortController();
  const status = $(".archive-status");
  status.textContent = "Loading filters…";
  status.hidden = false;
  if (!BASE && location.protocol === "file:") {
    archiveRequest = null;
    status.textContent = "Agency and category lists require a connection to the archive.";
    status.hidden = false;
    return;
  }
  try {
    const [stats, facets] = await Promise.all([api.stats(controller.signal), api.facets(controller.signal)]);
    if (controller.signal.aborted) return;
    archive = { stats, facets };
    status.hidden = true;
    status.replaceChildren();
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
  } finally {
    if (archiveRequest === controller) {
      archiveRequest = null;
      if (!archive.facets) {
        homeSearch.refresh();
        resultsSearch.refresh();
      }
    }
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
      ensureArchive();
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
      const message = archive.facets ? "No matches" :
        archiveRequest ? "Loading…" : "Connect to the archive to load these filters.";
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
}
