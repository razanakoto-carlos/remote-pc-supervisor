/*
 * remote.js — session d'assistance : affichage du flux JPEG dans un canvas
 * et envoi des événements souris/clavier (si l'utilisateur l'a autorisé).
 */
"use strict";

const agentId = param("id");
const canvas = document.getElementById("canvas");
const ctx = canvas.getContext("2d");
let sock, state = "idle", control = false;
let frames = 0, bytes = 0, lastStatsAt = performance.now();
const pressed = new Set();

function $(id) { return document.getElementById(id); }

function showMsg(text, kind) {
  const el = $("msg");
  el.className = "alert " + (kind || "info");
  el.textContent = text;
  if (!text) el.classList.add("hidden");
}

function setState(s, info) {
  state = s;
  const inSession = s === "pending" || s === "active";
  $("request-panel").classList.toggle("hidden", inSession);
  $("bar").classList.toggle("hidden", !inSession);
  $("screen").classList.toggle("hidden", !inSession);
  $("btn-request").disabled = false;

  if (s === "pending") {
    $("status").replaceChildren(h("span", { class: "badge warn" }, "En attente de l'utilisateur"));
    $("placeholder").classList.remove("hidden");
    canvas.classList.add("hidden");
    showMsg("");
  } else if (s === "active") {
    $("status").replaceChildren(h("span", { class: "badge ok" }, "Session active"));
    showMsg("");
  } else {
    canvas.classList.add("hidden");
    $("placeholder").classList.remove("hidden");
    releaseAll();
    if (info) showMsg(info.text, info.kind);
  }
  updateControl();
}

function updateControl() {
  $("control-badge").replaceChildren(state === "active"
    ? h("span", { class: "badge " + (control ? "ok" : "off") }, control ? "Contrôle autorisé" : "Affichage seul")
    : "");
  canvas.classList.toggle("view-only", !control);
  $("hint").textContent = state === "active"
    ? (control ? "Cliquez dans l'image pour lui donner le focus : la souris et le clavier sont transmis au poste."
      : "L'utilisateur n'a autorisé que l'affichage : vos actions ne sont pas transmises.")
    : "";
}

/* ---------- Réception des images ---------- */
async function onFrame(blob) {
  try {
    const bmp = await createImageBitmap(blob);
    if (canvas.width !== bmp.width || canvas.height !== bmp.height) {
      canvas.width = bmp.width;
      canvas.height = bmp.height;
    }
    ctx.drawImage(bmp, 0, 0);
    bmp.close();
    canvas.classList.remove("hidden");
    $("placeholder").classList.add("hidden");
    frames++;
    bytes += blob.size;
  } finally {
    sock.send({ t: "frame_ack" }); /* contrôle de flux : l'agent envoie l'image suivante */
  }
}

setInterval(() => {
  const dt = (performance.now() - lastStatsAt) / 1000;
  if (state === "active") {
    $("stats").textContent = `${canvas.width}×${canvas.height} · ${(frames / dt).toFixed(1)} img/s · ${(bytes / dt / 1024).toFixed(0)} Ko/s`;
  }
  frames = 0; bytes = 0; lastStatsAt = performance.now();
}, 2000);

/* ---------- Envoi des entrées ---------- */
function pos(e) {
  const r = canvas.getBoundingClientRect();
  return { x: (e.clientX - r.left) / r.width, y: (e.clientY - r.top) / r.height };
}
function sendInput(ev) { if (state === "active" && control) sock.send({ t: "input", ...ev }); }

let lastMove = 0;
canvas.addEventListener("mousemove", (e) => {
  const now = performance.now();
  if (now - lastMove < 33) return; /* ~30 événements/s max */
  lastMove = now;
  sendInput({ kind: "move", ...pos(e) });
});
canvas.addEventListener("mousedown", (e) => { canvas.focus(); e.preventDefault(); sendInput({ kind: "down", button: e.button, ...pos(e) }); });
canvas.addEventListener("mouseup", (e) => { e.preventDefault(); sendInput({ kind: "up", button: e.button, ...pos(e) }); });
canvas.addEventListener("contextmenu", (e) => e.preventDefault());
canvas.addEventListener("wheel", (e) => {
  e.preventDefault();
  sendInput({ kind: "wheel", dy: Math.sign(e.deltaY), ...pos(e) });
}, { passive: false });

canvas.addEventListener("keydown", (e) => {
  if (!control) return;
  e.preventDefault();
  pressed.add(e.key);
  sendInput({ kind: "keydown", key: e.key, code: e.code });
});
canvas.addEventListener("keyup", (e) => {
  if (!control) return;
  e.preventDefault();
  pressed.delete(e.key);
  sendInput({ kind: "keyup", key: e.key, code: e.code });
});
/* Perte du focus : on relâche tout pour éviter les touches « collées » sur le poste. */
function releaseAll() {
  for (const k of pressed) sendInput({ kind: "keyup", key: k, code: "" });
  pressed.clear();
}
canvas.addEventListener("blur", releaseAll);

/* ---------- Boutons ---------- */
$("request-form").addEventListener("submit", (e) => {
  e.preventDefault();
  $("btn-request").disabled = true;
  showMsg("Envoi de la demande…", "info");
  sock.send({ t: "remote_request", agent: agentId, reason: $("reason").value.trim() });
});
$("btn-stop").addEventListener("click", () => {
  releaseAll();
  sock.send({ t: "remote_stop" });
});
$("btn-fullscreen").addEventListener("click", () => {
  if (document.fullscreenElement) document.exitFullscreen();
  else $("screen").requestFullscreen().then(() => canvas.focus()).catch(() => {});
});
window.addEventListener("beforeunload", () => { if (state === "active" || state === "pending") sock.send({ t: "remote_stop" }); });

(async function main() {
  const me = await initPage("index.html", "technicien");
  if (!me || ROLE_LEVEL[me.role] < ROLE_LEVEL.technicien) return;
  if (!agentId) return showMsg("Aucun poste sélectionné.", "error");
  $("agent-name").textContent = agentId;
  $("back").href = `/poste.html?id=${encodeURIComponent(agentId)}`;
  $("back").textContent = `← ${agentId}`;

  sock = openSocket((msg, blob) => {
    if (blob) return onFrame(blob);
    if (msg.t !== "remote_state") return;
    if (msg.agent && msg.agent !== agentId) return;
    control = !!msg.control;
    switch (msg.state) {
      case "pending": setState("pending"); break;
      case "active": setState("active"); break;
      case "refused": setState("idle", { text: `Demande refusée : ${reasonLabel(msg.reason)}.`, kind: "error" }); break;
      case "ended": setState("idle", { text: `Session terminée : ${reasonLabel(msg.reason)}.`, kind: "info" }); break;
      case "error": setState("idle", { text: msg.reason, kind: "error" }); break;
    }
  }, () => {
    /* Reconnexion du WebSocket : le serveur a clos l'ancienne session. */
    if (state !== "idle") setState("idle", { text: "Connexion au serveur interrompue : la session a été fermée.", kind: "error" });
  });
  setState("idle");
})();
