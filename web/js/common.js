/*
 * common.js — fonctions partagées par toutes les pages.
 * Aucune donnée n'est insérée via innerHTML : tout passe par textContent (anti-XSS).
 */
"use strict";

const ROLE_LEVEL = { observateur: 1, technicien: 2, admin: 3 };

/* Création d'éléments DOM : h("td", {class: "num"}, "texte", autreElement) */
function h(tag, attrs, ...children) {
  const el = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs || {})) {
    if (v === null || v === undefined || v === false) continue;
    if (k === "class") el.className = v;
    else if (k.startsWith("on")) el.addEventListener(k.slice(2), v);
    else el.setAttribute(k, v === true ? "" : v);
  }
  for (const c of children.flat()) {
    if (c === null || c === undefined || c === false) continue;
    el.append(c instanceof Node ? c : document.createTextNode(String(c)));
  }
  return el;
}

async function api(path, options = {}) {
  const opts = { credentials: "same-origin", headers: {}, ...options };
  if (opts.body !== undefined && typeof opts.body !== "string") {
    opts.body = JSON.stringify(opts.body);
    opts.headers["Content-Type"] = "application/json";
  }
  const res = await fetch(path, opts);
  let data = null;
  try { data = await res.json(); } catch (_) { /* corps vide */ }
  if (res.status === 401 && !location.pathname.endsWith("login.html")) {
    location.href = "/login.html";
    throw new Error("session expirée");
  }
  if (!res.ok) throw new Error((data && data.error) || `Erreur ${res.status}`);
  return data;
}

/* ---------- Formatage ---------- */
function fmtDate(ts) {
  if (!ts) return "—";
  return new Date(ts * 1000).toLocaleString("fr-FR");
}
function fmtAgo(ts, now) {
  if (!ts) return "jamais";
  const s = Math.max(0, Math.round((now || Date.now() / 1000) - ts));
  if (s < 60) return `il y a ${s} s`;
  if (s < 3600) return `il y a ${Math.floor(s / 60)} min`;
  if (s < 86400) return `il y a ${Math.floor(s / 3600)} h`;
  return fmtDate(ts);
}
function fmtDuration(s) {
  if (s === null || s === undefined || s < 0) return "—";
  s = Math.round(s);
  const d = Math.floor(s / 86400), hh = Math.floor((s % 86400) / 3600), m = Math.floor((s % 3600) / 60);
  if (d) return `${d} j ${hh} h`;
  if (hh) return `${hh} h ${m} min`;
  if (m) return `${m} min ${s % 60} s`;
  return `${s} s`;
}

function meter(pct, invert) {
  const v = Math.max(0, Math.min(100, Number(pct) || 0));
  const level = invert ? (v < 10 ? "bad" : v < 20 ? "warn" : "") : (v > 90 ? "bad" : v > 75 ? "warn" : "");
  const fill = h("div", { class: "fill " + level });
  fill.style.width = v + "%";
  return h("div", { class: "meter" }, h("div", { class: "bar" }, fill), h("span", { class: "txt" }, v.toFixed(0) + " %"));
}

function stateBadge(agent) {
  if (agent.revoked) return h("span", { class: "badge bad" }, "Révoqué");
  if (!agent.online) return h("span", { class: "badge off" }, "Hors ligne");
  if (agent.session === "active") return h("span", { class: "badge warn" }, "Assistance en cours");
  if (agent.session === "pending") return h("span", { class: "badge warn" }, "Demande en attente");
  return h("span", { class: "badge ok" }, "En ligne");
}

const STATUS_LABELS = {
  en_attente: ["En attente", "warn"], en_cours: ["En cours", "warn"], terminee: ["Terminée", "ok"],
  refusee: ["Refusée", "off"], echec: ["Échec", "bad"],
};
const REASON_LABELS = {
  arret_utilisateur: "Arrêtée par l'utilisateur", arret_admin: "Arrêtée par l'administrateur",
  deconnexion_admin: "Page administrateur fermée", perte_connexion: "Perte de connexion du poste",
  refus_utilisateur: "Refusée par l'utilisateur", delai_depasse: "Pas de réponse (délai dépassé)",
  arret_serveur: "Arrêt du serveur", diagnostic_recu: "Diagnostic reçu", poste_occupe: "Poste déjà en session",
  capture_indisponible: "Capture d'écran indisponible sur le poste",
};
function statusBadge(st) {
  const [label, cls] = STATUS_LABELS[st] || [st, "plain"];
  return h("span", { class: "badge " + cls }, label);
}
function reasonLabel(r) { return r ? (REASON_LABELS[r] || r) : "—"; }

/* ---------- En-tête commun ---------- */
async function initPage(active, minRole) {
  let me;
  try { me = await api("/api/me"); } catch (_) { return null; }
  if (minRole && ROLE_LEVEL[me.role] < ROLE_LEVEL[minRole]) {
    document.querySelector("main").replaceChildren(
      h("div", { class: "alert error" }, "Droits insuffisants pour cette page."));
  }
  const links = [["index.html", "Postes", "observateur"], ["journal.html", "Journal", "technicien"],
    ["admin.html", "Administration", "admin"]];
  const nav = h("nav", {}, links.filter(([, , r]) => ROLE_LEVEL[me.role] >= ROLE_LEVEL[r])
    .map(([href, label]) => h("a", { href: "/" + href, class: href === active ? "active" : null }, label)));
  const logout = h("button", { class: "btn small secondary", onclick: async () => {
    await api("/api/logout", { method: "POST", body: {} }).catch(() => {});
    location.href = "/login.html";
  } }, "Déconnexion");
  const header = h("header", { class: "topbar" },
    h("span", { class: "brand" }, "◉ Supervision"), nav,
    h("div", { class: "user" }, h("span", { class: "ws-dot", id: "ws-dot", title: "Temps réel" }),
      h("span", {}, me.login), h("span", { class: "role" }, me.role), logout));
  document.body.prepend(header);
  return me;
}

/* ---------- WebSocket temps réel (reconnexion automatique) ---------- */
function openSocket(onMessage, onOpen) {
  let ws, closedByUs = false;
  const dot = () => document.getElementById("ws-dot");
  function connect() {
    ws = new WebSocket(`wss://${location.host}/ws`);
    ws.binaryType = "blob";
    ws.onopen = () => { dot() && dot().classList.add("on"); onOpen && onOpen(ws); };
    ws.onmessage = (ev) => {
      if (typeof ev.data !== "string") return onMessage(null, ev.data);
      let msg;
      try { msg = JSON.parse(ev.data); } catch (_) { return; }
      if (msg.t === "auth_expired") { closedByUs = true; location.href = "/login.html"; return; }
      onMessage(msg, null);
    };
    ws.onclose = () => {
      dot() && dot().classList.remove("on");
      if (!closedByUs) setTimeout(connect, 2000);
    };
  }
  connect();
  return {
    send: (obj) => ws && ws.readyState === 1 && ws.send(JSON.stringify(obj)),
    close: () => { closedByUs = true; ws && ws.close(); },
    raw: () => ws,
  };
}

function param(name) { return new URLSearchParams(location.search).get(name); }
