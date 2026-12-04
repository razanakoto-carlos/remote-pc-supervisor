#!/usr/bin/env bash
# Test d'intégration de bout en bout, dans un dossier temporaire isolé :
#   CA + certificats, base neuve, comptes, enrôlement, serveur, agent réel,
#   puis un client Node.js joue le rôle du navigateur (API REST + WebSocket).
#
#   ./tests/e2e.sh
#
# Prérequis : bin/server et bin/agent compilés, Node.js >= 22.
# Optionnel : Xvfb (ou XVFB=/chemin/Xvfb) pour tester aussi la capture d'écran.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
T="$(mktemp -d)"
PIDS=()
cleanup() {
  for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null || true; done
  wait 2>/dev/null || true
  rm -rf "$T"
}
trap cleanup EXIT

AGENT_PORT=15000
WEB_PORT=18443

echo "== Dossier de test : $T"
CERT_DIR="$T/certs" "$ROOT/scripts/gen_certs.sh" >/dev/null 2>&1

cat > "$T/server.conf" <<EOF
agent_port = $AGENT_PORT
web_listen = https://127.0.0.1:$WEB_PORT
cert = $T/certs/server.crt
key = $T/certs/server.key
db = $T/test.db
schema = $ROOT/db/schema.sql
web_root = $ROOT/web
heartbeat_interval = 1
heartbeat_timeout = 4
consent_timeout = 20
EOF

S="$ROOT/bin/server -c $T/server.conf"
SUP_ADMIN_PASSWORD='MotDePasse-Admin-1' $S --add-admin chef admin >/dev/null
SUP_ADMIN_PASSWORD='MotDePasse-Tech-1' $S --add-admin tech technicien >/dev/null
SUP_ADMIN_PASSWORD='MotDePasse-Obs-1' $S --add-admin obs observateur >/dev/null
TOKEN=$($S --add-agent e2e-01 | awk '/^  [0-9a-f]{64}$/ {print $1}')
[[ ${#TOKEN} -eq 64 ]] || { echo "enrôlement impossible"; exit 1; }

cat > "$T/agent.conf" <<EOF
server_host = 127.0.0.1
server_port = $AGENT_PORT
ca = $T/certs/ca.crt
agent_id = e2e-01
token = $TOKEN
fps = 10
ui = tty
EOF
sed "s/^token = .*/token = $(printf '0%.0s' {1..64})/" "$T/agent.conf" > "$T/bad.conf"

# ---- Écran virtuel (facultatif) ----
XVFB_BIN="${XVFB:-$(command -v Xvfb || true)}"
DISP=""
if [[ -n "$XVFB_BIN" ]]; then
  "$XVFB_BIN" :97 -screen 0 800x600x24 -nolisten tcp >"$T/xvfb.log" 2>&1 &
  PIDS+=($!)
  sleep 1
  DISP=":97"
  echo "== Écran virtuel Xvfb $DISP"
else
  echo "== Pas de Xvfb : la capture d'écran ne sera pas testée"
fi

# ---- Serveur ----
$S >"$T/server.log" 2>&1 &
PIDS+=($!)
sleep 1

# ---- Agent valide (consentement piloté par un tube nommé = « l'utilisateur ») ----
mkfifo "$T/user"
exec 9<>"$T/user"
DISPLAY="$DISP" "$ROOT/bin/agent" -v -c "$T/agent.conf" --ui tty <"$T/user" >"$T/agent.log" 2>&1 &
AGENT_PID=$!
PIDS+=($AGENT_PID)

# ---- Agent au jeton invalide (doit être refusé) ----
DISPLAY= "$ROOT/bin/agent" -c "$T/bad.conf" --ui tty </dev/null >"$T/bad.log" 2>&1 &
PIDS+=($!)

set +e
NODE_EXTRA_CA_CERTS="$T/certs/ca.crt" BASE="https://127.0.0.1:$WEB_PORT" USER_FIFO="$T/user" AGENT_LOG="$T/agent.log" \
  AGENT_PID=$AGENT_PID HAVE_DISPLAY=$([[ -n "$DISP" ]] && echo 1 || echo 0) \
  node "$ROOT/tests/e2e.mjs"
RC=$?
set -e

if [[ $RC -ne 0 ]]; then
  echo "---- server.log ----"; tail -40 "$T/server.log"
  echo "---- agent.log ----"; tail -40 "$T/agent.log"
fi
exit $RC
