"use strict";

let agents = [];
let serverNow = Date.now() / 1000;
let clockSkew = 0;

function render() {
  const q = document.getElementById("filter").value.trim().toLowerCase();
  const now = Date.now() / 1000 - clockSkew;
  const tbody = document.getElementById("agents");
  const list = agents
    .filter((a) => !q || [a.id, a.hostname, a.ip, a.user, a.os].join(" ").toLowerCase().includes(q))
    .sort((a, b) => (b.online - a.online) || a.id.localeCompare(b.id));

  document.getElementById("st-total").textContent = agents.filter((a) => !a.revoked).length;
  document.getElementById("st-online").textContent = agents.filter((a) => a.online).length;
  document.getElementById("st-offline").textContent = agents.filter((a) => !a.online && !a.revoked).length;
  document.getElementById("st-sessions").textContent = agents.filter((a) => a.session === "active").length;

  if (!list.length) {
    tbody.replaceChildren(h("tr", {}, h("td", { colspan: 11, class: "empty" },
      agents.length ? "Aucun poste ne correspond au filtre." :
        "Aucun poste enregistré. Ajoutez-en un depuis Administration ou avec « server --add-agent ».")));
    return;
  }
  tbody.replaceChildren(...list.map((a) => h("tr", {},
    h("td", {}, stateBadge(a)),
    h("td", {}, h("a", { href: `/poste.html?id=${encodeURIComponent(a.id)}` }, h("strong", {}, a.id))),
    h("td", {}, a.hostname || "—"),
    h("td", { class: "mono" }, a.ip || "—"),
    h("td", {}, a.os || "—"),
    h("td", {}, a.online ? (a.user || "—") : "—"),
    h("td", {}, a.online ? meter(a.cpu) : "—"),
    h("td", {}, a.online ? meter(a.mem_used_pct) : "—"),
    h("td", {}, a.online ? meter(a.disk_free_pct, true) : "—"),
    h("td", { title: fmtDate(a.last_seen) }, fmtAgo(a.last_seen, now)),
    h("td", {}, h("a", { class: "btn small secondary", href: `/poste.html?id=${encodeURIComponent(a.id)}` }, "Ouvrir")),
  )));
}

(async function main() {
  const me = await initPage("index.html");
  if (!me) return;
  document.getElementById("filter").addEventListener("input", render);

  openSocket((msg) => {
    if (msg && msg.t === "agents") {
      agents = msg.agents;
      serverNow = msg.now;
      clockSkew = Date.now() / 1000 - serverNow;
      render();
    }
  });
  setInterval(render, 1000); /* rafraîchit « il y a N s » */
})();
