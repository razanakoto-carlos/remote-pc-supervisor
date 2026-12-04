// Client de test « navigateur » : API REST + WebSocket du serveur de supervision.
// Lancé par tests/e2e.sh (variables BASE, USER_FIFO, AGENT_PID, HAVE_DISPLAY).
import { appendFileSync, readFileSync } from "node:fs";

const BASE = process.env.BASE;
const HOST = new URL(BASE).host;
const HAVE_DISPLAY = process.env.HAVE_DISPLAY === "1";
let failures = 0, passes = 0;

function ok(cond, label) {
  if (cond) { passes++; console.log(`  ✔ ${label}`); }
  else { failures++; console.log(`  ✘ ${label}`); }
}
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const userTypes = (txt) => appendFileSync(process.env.USER_FIFO, txt + "\n"); // l'utilisateur du poste
const promptCount = () => (readFileSync(process.env.AGENT_LOG, "utf8").match(/DEMANDE D'ASSISTANCE/g) || []).length;
let promptsSeen = 0;
/* L'utilisateur ne peut répondre qu'après avoir vu la demande s'afficher. */
async function userAnswers(txt) {
  await waitFor(() => promptCount() > promptsSeen, 8000, "affichage de la demande sur le poste");
  promptsSeen = promptCount();
  userTypes(txt);
}

async function call(path, { method = "GET", body, cookie, headers = {} } = {}) {
  const h = { ...headers };
  if (cookie) h.Cookie = cookie;
  if (body !== undefined) h["Content-Type"] = "application/json";
  const res = await fetch(BASE + path, { method, headers: h, body: body === undefined ? undefined : JSON.stringify(body) });
  const text = await res.text();
  let json = null;
  try { json = JSON.parse(text); } catch (_) { /* CSV */ }
  return { status: res.status, json, text, res };
}

async function login(user, password) {
  const r = await call("/api/login", { method: "POST", body: { login: user, password } });
  const sc = r.res.headers.get("set-cookie") || "";
  return { ...r, cookie: sc.split(";")[0], setCookie: sc };
}

async function waitFor(fn, ms, label) {
  const end = Date.now() + ms;
  while (Date.now() < end) {
    const v = await fn();
    if (v) return v;
    await sleep(200);
  }
  throw new Error("délai dépassé : " + label);
}

/* WebSocket avec file de messages consultable. */
function openWs(cookie) {
  return new Promise((resolve, reject) => {
    const ws = new WebSocket(`wss://${HOST}/ws`, { headers: { Cookie: cookie, Origin: BASE } });
    ws.binaryType = "arraybuffer";
    const msgs = [];
    const waiters = [];
    ws.onmessage = (ev) => {
      const m = typeof ev.data === "string" ? JSON.parse(ev.data) : { binary: new Uint8Array(ev.data) };
      msgs.push(m);
      for (const w of [...waiters]) if (w.pred(m)) { waiters.splice(waiters.indexOf(w), 1); w.resolve(m); }
    };
    ws.onerror = (e) => reject(new Error("WebSocket : " + (e.message || "erreur")));
    ws.onopen = () => resolve({
      ws, msgs,
      send: (o) => ws.send(JSON.stringify(o)),
      next(pred, ms = 8000, label = "message") {
        const found = msgs.find(pred);
        if (found) { msgs.splice(msgs.indexOf(found), 1); return Promise.resolve(found); }
        return new Promise((res, rej) => {
          const w = { pred, resolve: (m) => { clearTimeout(t); msgs.splice(msgs.indexOf(m), 1); res(m); } };
          const t = setTimeout(() => { waiters.splice(waiters.indexOf(w), 1); rej(new Error("délai dépassé : " + label)); }, ms);
          waiters.push(w);
        });
      },
      clear() { msgs.length = 0; },
    });
  });
}

const state = (s) => (m) => m.t === "remote_state" && m.state === s;

try {
  console.log("Authentification et autorisations");
  ok((await call("/api/agents")).status === 401, "API refusée sans session");
  ok((await login("chef", "mauvais")).status === 401, "mauvais mot de passe refusé");
  const admin = await login("chef", "MotDePasse-Admin-1");
  ok(admin.status === 200 && admin.json.role === "admin", "connexion admin");
  ok(/HttpOnly/.test(admin.setCookie) && /Secure/.test(admin.setCookie) && /SameSite=Strict/.test(admin.setCookie),
    "cookie de session HttpOnly + Secure + SameSite=Strict");
  const tech = await login("tech", "MotDePasse-Tech-1");
  const obs = await login("obs", "MotDePasse-Obs-1");
  ok(tech.status === 200 && obs.status === 200, "connexion technicien et observateur");
  const static_ = await call("/index.html");
  ok(/default-src 'self'/.test(static_.res.headers.get("content-security-policy") || ""), "en-tête CSP présent");

  console.log("Supervision (heartbeats)");
  const agent = await waitFor(async () => {
    const r = await call("/api/agents", { cookie: obs.cookie });
    return r.json.agents.find((a) => a.id === "e2e-01" && a.online);
  }, 10000, "agent en ligne");
  ok(agent.online && agent.hostname && agent.ip === "127.0.0.1", `poste e2e-01 en ligne (${agent.hostname}, ${agent.os})`);
  const t0 = agent.last_seen;
  await sleep(2200);
  const again = (await call("/api/agents", { cookie: obs.cookie })).json.agents.find((a) => a.id === "e2e-01");
  ok(again.last_seen > t0, "dernier contact actualisé par les heartbeats");
  ok(typeof again.mem_used_pct === "number" && again.mem_used_pct > 0, `mesures du heartbeat (RAM ${again.mem_used_pct} %)`);

  console.log("Diagnostic");
  ok((await call("/api/agents/e2e-01/diagnostic", { method: "POST", body: {}, cookie: obs.cookie })).status === 403,
    "observateur : diagnostic interdit (403)");
  ok((await call("/api/agents/e2e-01/diagnostic", { method: "POST", body: {}, cookie: tech.cookie,
    headers: { Origin: "https://attaquant.example" } })).status === 403, "origine étrangère refusée (CSRF)");
  const ws = await openWs(tech.cookie);
  const d = await call("/api/agents/e2e-01/diagnostic", { method: "POST", body: {}, cookie: tech.cookie });
  ok(d.status === 202 && d.json.intervention > 0, "diagnostic demandé");
  const diag = await ws.next((m) => m.t === "diag" && m.intervention === d.json.intervention, 8000, "diag");
  ok(diag.data.memory.available_mb > 0 && diag.data.disks.length > 0,
    `diagnostic reçu : RAM dispo ${diag.data.memory.available_mb} Mo, ${diag.data.disks.length} disque(s), ${diag.data.process_count} processus`);

  console.log("Assistance à distance");
  ws.send({ t: "remote_request", agent: "e2e-01", reason: "x" });
  ok((await ws.next(state("error"))).reason.includes("motif"), "motif obligatoire");
  const wsObs = await openWs(obs.cookie);
  wsObs.send({ t: "remote_request", agent: "e2e-01", reason: "test observateur" });
  ok((await wsObs.next(state("error"))).reason.includes("droits"), "observateur : assistance interdite");
  wsObs.ws.close();

  if (HAVE_DISPLAY) {
    // 1) Acceptation avec contrôle puis arrêt par l'utilisateur
    ws.send({ t: "remote_request", agent: "e2e-01", reason: "Test de bout en bout" });
    await ws.next(state("pending"), 5000, "pending");
    ok(true, "demande en attente de l'utilisateur");
    await userAnswers("c");
    const act = await ws.next(state("active"), 8000, "active");
    ok(act.control === true && act.width === 800 && act.height === 600, `session active avec contrôle (${act.width}x${act.height})`);
    const f1 = await ws.next((m) => m.binary, 8000, "image");
    ok(f1.binary[0] === 0xff && f1.binary[1] === 0xd8, `image JPEG reçue (${f1.binary.length} octets)`);
    ws.send({ t: "input", kind: "move", x: 0.5, y: 0.5 });
    ws.send({ t: "input", kind: "down", x: 0.5, y: 0.5, button: 0 });
    ws.send({ t: "input", kind: "up", x: 0.5, y: 0.5, button: 0 });
    ws.send({ t: "input", kind: "keydown", key: "a", code: "KeyA" });
    ws.send({ t: "input", kind: "keyup", key: "a", code: "KeyA" });
    ws.send({ t: "frame_ack" });
    await sleep(500);
    userTypes("c"); // l'utilisateur retire le contrôle
    const rev = await ws.next((m) => m.t === "remote_state" && m.state === "active" && m.control === false, 5000, "contrôle retiré");
    ok(rev.control === false, "l'utilisateur retire le contrôle en cours de session");
    await sleep(300);
    userTypes("s"); // l'utilisateur arrête
    const end1 = await ws.next(state("ended"), 5000, "fin");
    ok(end1.reason === "arret_utilisateur", "session arrêtée par l'utilisateur");

    // 2) Refus
    ws.send({ t: "remote_request", agent: "e2e-01", reason: "Deuxième demande" });
    await ws.next(state("pending"));
    await userAnswers("n");
    const ref = await ws.next(state("refused"), 5000, "refus");
    ok(ref.reason === "refus_utilisateur", "demande refusée par l'utilisateur");

    // 3) Affichage seul, puis arrêt par l'administrateur
    ws.send({ t: "remote_request", agent: "e2e-01", reason: "Troisième demande" });
    await ws.next(state("pending"));
    await userAnswers("v");
    const act3 = await ws.next(state("active"));
    ok(act3.control === false, "session en affichage seul");
    ws.send({ t: "remote_stop" });
    const end3 = await ws.next(state("ended"));
    ok(end3.reason === "arret_admin", "session arrêtée par l'administrateur");
  } else {
    ws.send({ t: "remote_request", agent: "e2e-01", reason: "Sans écran" });
    await ws.next(state("pending"));
    const ref = await ws.next(state("refused"));
    ok(ref.reason === "capture_indisponible", "sans écran : refus automatique « capture indisponible »");
  }

  console.log("Traçabilité");
  const list = (await call("/api/interventions?agent=e2e-01", { cookie: tech.cookie })).json.interventions;
  const dg = list.find((i) => i.id === d.json.intervention);
  ok(dg && dg.status === "terminee" && dg.started_at && dg.ended_at, "diagnostic tracé (début, fin, statut)");
  const detail = (await call(`/api/interventions/${d.json.intervention}`, { cookie: tech.cookie })).json;
  ok(detail.diagnostic && detail.diagnostic.memory, "résultat du diagnostic enregistré");
  if (HAVE_DISPLAY) {
    const a1 = list.find((i) => i.reason === "Test de bout en bout");
    ok(a1 && a1.admin_login === "tech" && a1.status === "terminee" && a1.end_reason === "arret_utilisateur"
      && a1.control_granted === 1 && a1.started_at && a1.ended_at >= a1.started_at, "assistance n°1 tracée (admin, début/fin, contrôle)");
    const a1d = (await call(`/api/interventions/${a1.id}`, { cookie: tech.cookie })).json;
    ok(a1d.diagnostic && a1d.diagnostic.hostname, "diagnostic automatique joint à la session");
    ok(list.some((i) => i.reason === "Deuxième demande" && i.status === "refusee"), "refus tracé");
    ok(list.some((i) => i.reason === "Troisième demande" && i.end_reason === "arret_admin" && i.control_granted === 0),
      "arrêt administrateur tracé");
  }
  const csv = await call("/api/interventions.csv", { cookie: tech.cookie });
  ok(csv.status === 200 && csv.text.startsWith('"id";"agent_id"'), "export CSV");
  ok((await call("/api/audit", { cookie: tech.cookie })).status === 403, "technicien : audit interdit");
  const audit = (await call("/api/audit", { cookie: admin.cookie })).json.audit;
  ok(audit.some((e) => e.action === "agent_auth_refusee"), "agent au jeton invalide refusé et tracé");
  ok(audit.some((e) => e.action === "connexion_refusee" && e.actor === "chef"), "échec de connexion tracé");

  console.log("Détection de perte de connexion");
  process.kill(Number(process.env.AGENT_PID), "SIGKILL");
  await waitFor(async () => {
    const r = await call("/api/agents", { cookie: obs.cookie });
    return r.json.agents.find((a) => a.id === "e2e-01" && !a.online);
  }, 8000, "agent hors ligne");
  ok(true, "poste marqué hors ligne après arrêt brutal de l'agent");

  console.log("Verrouillage du compte");
  for (let i = 0; i < 5; i++) await login("obs", "faux-mot-de-passe");
  const locked = await login("obs", "MotDePasse-Obs-1");
  ok(locked.status === 401 && /verrouill/.test(locked.json.error), "compte verrouillé après 5 échecs");

  ws.ws.close();
} catch (e) {
  failures++;
  console.log("  ✘ " + e.message);
}

console.log(`\n${passes} vérification(s) réussie(s), ${failures} échec(s)`);
process.exit(failures ? 1 : 0);
