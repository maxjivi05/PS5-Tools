"use strict";

const I18N = (() => {
  const LANGS = [
    { id: "en", name: "English" },
    { id: "de", name: "Deutsch" },
    { id: "es", name: "Español" },
    { id: "fr", name: "Français" },
    { id: "ja", name: "日本語" }
  ];
  let strings = {};
  let fallback = {};
  let current = "en";

  function resolve(pref) {
    if (pref && pref !== "auto" && LANGS.some(l => l.id === pref)) return pref;
    const nav = (navigator.languages && navigator.languages[0]) || navigator.language || "en";
    const short = nav.toLowerCase().split("-")[0];
    return LANGS.some(l => l.id === short) ? short : "en";
  }

  async function fetchLang(id) {
    const r = await fetch("/i18n/" + id + ".json", { cache: "no-cache" });
    if (!r.ok) throw new Error("i18n " + id);
    return r.json();
  }

  async function load(pref) {
    const id = resolve(pref);
    if (!Object.keys(fallback).length) fallback = await fetchLang("en");
    strings = id === "en" ? fallback : await fetchLang(id).catch(() => fallback);
    current = id;
    document.documentElement.lang = id;
    return id;
  }

  function t(key, args) {
    let s = strings[key];
    if (s === undefined) s = fallback[key];
    if (s === undefined) return key;
    if (args) {
      s = s.replace(/\{(\w+)\}/g, (m, k) => (args[k] !== undefined ? String(args[k]) : m));
    }
    return s;
  }

  function has(key) {
    return strings[key] !== undefined || fallback[key] !== undefined;
  }

  return { LANGS, load, t, has, get lang() { return current; } };
})();

const t = I18N.t;
