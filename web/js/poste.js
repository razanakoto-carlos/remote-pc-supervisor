"use strict";

const agentId = param("id");
let me, agent, pendingDiag = null;

function showMsg(text, kind) {
  const el = document.getElementById("msg");
  el.className = "alert " + (kind || "info");
  el.textContent = text;
  if (!text) el.classList.add("hidden");
}

function kv(dl, pairs) {
  dl.replaceChildren(...pairs.flatMap(([k, v]) => [h("dt", {}, k), h("dd", {}, v ?? "—")]));
}

function renderAgent(now) {
  document.getElementById("title").textContent = agent.id;
  document.getElementById("state").replaceChildren(stateBadge(agent));
  kv(document.getElementById("ident"), [
    ["Nom d'hôte", agent.hostname || "—"], ["Système", agent.os || "—"], ["Adresse IP", agent.ip || "—"],
    ["Connecté depuis", agent.online ? fmtDate(agent.connected_at) : "—"],
    ["Dernier contact", `${fmtAgo(agent.last_seen, now)} (${fmtDate(agent.last_seen)})`],
  ]);
  kv(document.getElementById("live"), agent.online ? [
    ["Utilisateur", agent.user || "aucun"], ["CPU", meter(agent.cpu)], ["RAM utilisée", meter(agent.mem_used_pct)],
    ["Disque libre (/)", meter(agent.disk_free_pct, true)], ["Allumé depuis", fmtDuration(agent.uptime)],
    ["Session", agent.session === "none" ? "aucune" : `${agent.session} (${agent.session_admin})`],
  ] : [["État", "Poste hors ligne : les mesures ne sont plus actualisées."]]);

  const canAct = ROLE_LEVEL[me.role] >= ROLE_LEVEL.technicien;
  const diagBtn = document.getElementById("btn-diag");
  const remoteBtn = document.getElementById("btn-remote");
  diagBtn.classList.toggle("hidden", !canAct);
  remoteBtn.classList.toggle("hidden", !canAct);
  diagBtn.disabled = !agent.online || pendingDiag !== null;
  remoteBtn.href = `/remote.html?id=${encodeURIComponent(agent.id)}`;
  remoteBtn.classList.toggle("disabled", !agent.online);
}

function renderHistory(list) {
  const tbody = document.getElementById("history");
  document.getElementById("history-panel").classList.remove("hidden");
  if (!list || !list.length) {
    tbody.replaceChildren(h("tr", {}, h("td", { colspan: 8, class: "empty" }, "Aucune intervention.")));
    return;
  }
  tbody.replaceChildren(...list.map((i) => h("tr", {},
    h("td", {}, h("a", { href: `/journal.html?open=${i.id}` }, `#${i.id}`)),
    h("td", {}, i.type), h("td", {}, i.admin_login), h("td", {}, fmtDate(i.requested_at)),
    h("td", {}, fmtDate(i.started_at)), h("td", {}, fmtDate(i.ended_at)),
    h("td", {}, statusBadge(i.status)), h("td", {}, reasonLabel(i.end_reason)))));
}

function showDiag(data, ts) {
  document.getElementById("diag").replaceChildren(renderDiag(data));
  document.getElementById("diag").classList.remove("muted");
  document.getElementById("diag-date").textContent = ts ? `Collecté le ${fmtDate(ts)}` : "";
}

async function load() {
  const data = await api(`/api/agents/${encodeURIComponent(agentId)}`);
  agent = data;
  renderAgent(data.now);
  if (data.last_diag) showDiag(data.last_diag, data.last_diag.collected_at);
  if (data.interventions) renderHistory(data.interventions);
}

(async function main() {
  me = await initPage("index.html");
  if (!me) return;
  if (!agentId) return showMsg("Aucun poste sélectionné.", "error");
  try { await load(); } catch (e) { return showMsg(e.message, "error"); }

  document.getElementById("btn-diag").addEventListener("click", async () => {
    try {
      const r = await api(`/api/agents/${encodeURIComponent(agentId)}/diagnostic`, { method: "POST", body: {} });
      pendingDiag = r.intervention;
      showMsg(`Diagnostic demandé (intervention #${pendingDiag})… en attente de la réponse du poste.`, "info");
      renderAgent();
      setTimeout(() => {
        if (pendingDiag === r.intervention) {
          pendingDiag = null;
          showMsg("Le poste n'a pas répondu dans les 20 s.", "error");
          renderAgent();
        }
      }, 20000);
    } catch (e) { showMsg(e.message, "error"); }
  });

  openSocket(async (msg) => {
    if (!msg) return;
    if (msg.t === "agents") {
      const a = msg.agents.find((x) => x.id === agentId);
      if (a) { agent = { ...agent, ...a }; renderAgent(msg.now); }
    } else if (msg.t === "diag" && msg.agent === agentId) {
      showDiag(msg.data, msg.data.collected_at);
      if (pendingDiag !== null && msg.intervention === pendingDiag) {
        showMsg(`Diagnostic reçu et enregistré (intervention #${pendingDiag}).`, "ok");
        pendingDiag = null;
        const data = await api(`/api/agents/${encodeURIComponent(agentId)}`).catch(() => null);
        if (data && data.interventions) renderHistory(data.interventions);
        renderAgent();
      }
    }
  });
})();
