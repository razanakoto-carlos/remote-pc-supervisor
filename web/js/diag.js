/*
 * diag.js — affichage lisible d'un diagnostic système (réutilisé par
 * la page poste et par le journal).
 */
"use strict";

function renderDiag(d) {
  if (!d) return h("div", { class: "muted" }, "Aucun diagnostic.");
  const mem = d.memory || {}, cpu = d.cpu || {};

  const summary = h("div", { class: "grid cols-4" },
    h("div", { class: "stat" }, h("div", { class: "label" }, "RAM disponible"),
      h("div", { class: "value" }, `${(mem.available_mb / 1024).toFixed(1)} Go`),
      h("div", { class: "muted" }, `sur ${(mem.total_mb / 1024).toFixed(1)} Go`), meter(mem.used_pct)),
    h("div", { class: "stat" }, h("div", { class: "label" }, "Processeur"),
      h("div", { class: "value" }, `${(cpu.usage_pct ?? 0).toFixed(0)} %`),
      h("div", { class: "muted" }, cpu.load ? `${cpu.cores} cœurs · charge ${cpu.load.join(" / ")}` : `${cpu.cores} cœurs`)),
    h("div", { class: "stat" }, h("div", { class: "label" }, "Allumé depuis"),
      h("div", { class: "value" }, fmtDuration(d.uptime_s)),
      h("div", { class: "muted" }, `${d.process_count} processus`)),
    h("div", { class: "stat" }, h("div", { class: "label" }, "Swap libre"),
      h("div", { class: "value" }, `${(mem.swap_free_mb / 1024).toFixed(1)} Go`),
      h("div", { class: "muted" }, cpu.temp_c ? `Température max ${cpu.temp_c} °C` : `sur ${(mem.swap_total_mb / 1024).toFixed(1)} Go`)),
  );

  const disks = h("table", {},
    h("thead", {}, h("tr", {}, ["Point de montage", "Périphérique", "Type", "Taille", "Libre", "Utilisation"].map((t) => h("th", {}, t)))),
    h("tbody", {}, (d.disks || []).map((k) => h("tr", {},
      h("td", { class: "mono" }, k.mount), h("td", { class: "mono" }, k.device), h("td", {}, k.fs),
      h("td", { class: "num" }, `${k.total_gb} Go`), h("td", { class: "num" }, `${k.free_gb} Go`),
      h("td", {}, meter(k.used_pct))))));

  const net = h("table", {},
    h("thead", {}, h("tr", {}, ["Interface", "Famille", "Adresse"].map((t) => h("th", {}, t)))),
    h("tbody", {}, (d.network || []).map((n) => h("tr", {},
      h("td", {}, n.iface), h("td", {}, n.family), h("td", { class: "mono" }, n.address)))));

  const top = h("table", {},
    h("thead", {}, h("tr", {}, ["PID", "Processus", "Mémoire"].map((t) => h("th", {}, t)))),
    h("tbody", {}, (d.top_memory || []).map((p) => h("tr", {},
      h("td", { class: "num" }, p.pid), h("td", {}, p.name), h("td", { class: "num" }, `${p.rss_mb} Mo`)))));

  return h("div", {},
    summary,
    h("div", { class: "grid cols-2" },
      h("div", {}, h("h3", {}, "Disques"), h("div", { class: "table-wrap" }, disks)),
      h("div", {},
        h("h3", {}, "Système"),
        h("dl", { class: "kv" },
          h("dt", {}, "OS"), h("dd", {}, d.os), h("dt", {}, "Noyau"), h("dd", {}, `${d.kernel} (${d.arch})`),
          h("dt", {}, "Utilisateurs"), h("dd", {}, (d.users || []).join(", ") || "aucun")),
        h("h3", {}, "Réseau"), net)),
    h("h3", {}, "Processus les plus gourmands en mémoire"), top);
}
