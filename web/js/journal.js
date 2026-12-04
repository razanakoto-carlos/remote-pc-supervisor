"use strict";

function $(id) { return document.getElementById(id); }

function query() {
  const p = new URLSearchParams();
  const set = (k, v) => { if (v) p.set(k, v); };
  set("agent", $("f-agent").value.trim());
  set("admin", $("f-admin").value.trim());
  set("type", $("f-type").value);
  set("status", $("f-status").value);
  if ($("f-from").value) p.set("from", Math.floor(new Date($("f-from").value + "T00:00:00").getTime() / 1000));
  if ($("f-to").value) p.set("to", Math.floor(new Date($("f-to").value + "T23:59:59").getTime() / 1000));
  return p.toString();
}

async function load() {
  const q = query();
  $("btn-csv").href = "/api/interventions.csv" + (q ? "?" + q : "");
  const data = await api("/api/interventions" + (q ? "?" + q + "&" : "?") + "limit=500");
  const rows = data.interventions;
  if (!rows.length) {
    $("rows").replaceChildren(h("tr", {}, h("td", { colspan: 12, class: "empty" }, "Aucune intervention.")));
    return;
  }
  $("rows").replaceChildren(...rows.map((i) => h("tr", {},
    h("td", {}, `#${i.id}`),
    h("td", {}, h("a", { href: `/poste.html?id=${encodeURIComponent(i.agent_id)}` }, i.agent_id)),
    h("td", {}, i.admin_login), h("td", {}, i.type), h("td", {}, i.reason || "—"),
    h("td", {}, fmtDate(i.started_at)), h("td", {}, fmtDate(i.ended_at)),
    h("td", {}, i.started_at && i.ended_at ? fmtDuration(i.ended_at - i.started_at) : "—"),
    h("td", {}, i.type === "assistance" ? (i.control_granted ? "oui" : "non") : "—"),
    h("td", {}, statusBadge(i.status)), h("td", {}, reasonLabel(i.end_reason)),
    h("td", {}, h("button", { class: "btn small secondary", onclick: () => openDetail(i.id) }, "Détail")))));
}

async function openDetail(id) {
  const i = await api(`/api/interventions/${id}`);
  const close = () => back.remove();
  const back = h("div", { class: "modal-back", onclick: (e) => { if (e.target === back) close(); } },
    h("div", { class: "modal" },
      h("div", { class: "modal-head" }, h("h2", {}, `Intervention #${i.id}`),
        h("button", { class: "btn small secondary", onclick: close }, "Fermer")),
      h("dl", { class: "kv" },
        h("dt", {}, "Poste"), h("dd", {}, i.agent_id),
        h("dt", {}, "Administrateur"), h("dd", {}, i.admin_login),
        h("dt", {}, "Type"), h("dd", {}, i.type),
        h("dt", {}, "Motif"), h("dd", {}, i.reason || "—"),
        h("dt", {}, "Demandée le"), h("dd", {}, fmtDate(i.requested_at)),
        h("dt", {}, "Début"), h("dd", {}, fmtDate(i.started_at)),
        h("dt", {}, "Fin"), h("dd", {}, fmtDate(i.ended_at)),
        h("dt", {}, "Statut"), h("dd", {}, statusBadge(i.status)),
        h("dt", {}, "Motif de fin"), h("dd", {}, reasonLabel(i.end_reason)),
        h("dt", {}, "Contrôle accordé"), h("dd", {}, i.control_granted ? "oui" : "non")),
      h("h2", {}, "Résultat du diagnostic"),
      typeof i.diagnostic === "object" && i.diagnostic ? renderDiag(i.diagnostic)
        : h("p", { class: "muted" }, "Aucun diagnostic enregistré pour cette intervention.")));
  document.body.append(back);
}

(async function main() {
  const me = await initPage("journal.html", "technicien");
  if (!me || ROLE_LEVEL[me.role] < ROLE_LEVEL.technicien) return;
  $("filters").addEventListener("submit", (e) => { e.preventDefault(); load(); });
  await load();
  const open = param("open");
  if (open) openDetail(Number(open));
})();
