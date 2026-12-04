"use strict";

function $(id) { return document.getElementById(id); }
let me;

function showMsg(text, kind) {
  const el = $("msg");
  el.className = "alert " + (kind || "info");
  el.textContent = text;
  if (!text) el.classList.add("hidden");
  window.scrollTo({ top: 0, behavior: "smooth" });
}

async function loadAgents() {
  const { agents } = await api("/api/registered-agents");
  $("agents").replaceChildren(...(agents.length ? agents.map((a) => h("tr", {},
    h("td", {}, h("a", { href: `/poste.html?id=${encodeURIComponent(a.id)}` }, a.id)),
    h("td", {}, a.hostname || "—"), h("td", { class: "mono" }, a.ip || "—"),
    h("td", {}, fmtDate(a.created_at)), h("td", {}, fmtDate(a.last_seen)),
    h("td", {}, a.revoked ? h("span", { class: "badge bad" }, "Révoqué") : h("span", { class: "badge ok" }, "Autorisé")),
    h("td", {}, a.revoked ? "" : h("button", { class: "btn small danger", onclick: async () => {
      if (!confirm(`Révoquer le poste ${a.id} ? Il sera déconnecté et ne pourra plus se reconnecter.`)) return;
      try { await api(`/api/agents/${encodeURIComponent(a.id)}/revoke`, { method: "POST", body: {} }); showMsg(`Poste ${a.id} révoqué.`, "ok"); }
      catch (e) { showMsg(e.message, "error"); }
      refresh();
    } }, "Révoquer")))) : [h("tr", {}, h("td", { colspan: 7, class: "empty" }, "Aucun poste."))]));
}

async function loadAdmins() {
  const { admins } = await api("/api/admins");
  $("admins").replaceChildren(...admins.map((a) => h("tr", {},
    h("td", {}, a.login), h("td", {}, a.role), h("td", {}, fmtDate(a.created_at)), h("td", {}, fmtDate(a.last_login)),
    h("td", {}, a.active ? h("span", { class: "badge ok" }, "Actif") : h("span", { class: "badge off" }, "Désactivé")),
    h("td", {}, a.login === me.login ? "" : h("button", { class: "btn small secondary", onclick: async () => {
      try { await api(`/api/admins/${encodeURIComponent(a.login)}/${a.active ? "disable" : "enable"}`, { method: "POST", body: {} }); }
      catch (e) { showMsg(e.message, "error"); }
      refresh();
    } }, a.active ? "Désactiver" : "Réactiver")))));
}

async function loadAudit() {
  const { audit } = await api("/api/audit?limit=200");
  $("audit").replaceChildren(...audit.map((e) => h("tr", {},
    h("td", {}, fmtDate(e.ts)), h("td", {}, e.actor), h("td", { class: "mono" }, e.action),
    h("td", {}, e.target || "—"), h("td", {}, e.detail || "—"))));
}

function refresh() { return Promise.all([loadAgents(), loadAdmins(), loadAudit()]).catch((e) => showMsg(e.message, "error")); }

(async function main() {
  me = await initPage("admin.html", "admin");
  if (!me || me.role !== "admin") return;

  $("agent-form").addEventListener("submit", async (e) => {
    e.preventDefault();
    try {
      const r = await api("/api/agents", { method: "POST", body: { id: $("agent-id").value.trim() } });
      $("token-box").textContent = `agent_id = ${r.id}\ntoken = ${r.token}`;
      $("token-box").style.whiteSpace = "pre";
      $("token-out").classList.remove("hidden");
      $("agent-id").value = "";
      refresh();
    } catch (ex) { showMsg(ex.message, "error"); }
  });

  $("admin-form").addEventListener("submit", async (e) => {
    e.preventDefault();
    try {
      await api("/api/admins", { method: "POST", body: { login: $("new-login").value.trim(), password: $("new-pwd").value, role: $("new-role").value } });
      showMsg(`Compte ${$("new-login").value.trim()} créé.`, "ok");
      $("admin-form").reset();
      refresh();
    } catch (ex) { showMsg(ex.message, "error"); }
  });

  $("pwd-form").addEventListener("submit", async (e) => {
    e.preventDefault();
    try {
      await api("/api/me/password", { method: "POST", body: { old: $("old-pwd").value, new: $("new-pwd2").value } });
      showMsg("Mot de passe modifié.", "ok");
      $("pwd-form").reset();
    } catch (ex) { showMsg(ex.message, "error"); }
  });

  refresh();
})();
