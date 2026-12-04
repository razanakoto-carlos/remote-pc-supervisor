#!/usr/bin/env bash
# Test de charge de la supervision : enrôle et lance N agents sur cette machine.
#
#   ./scripts/fake_agents.sh 5            # lance test-01 .. test-05
#   ./scripts/fake_agents.sh stop         # arrête tous les agents de test
#
# Le serveur doit tourner (./bin/server). Chaque agent a sa propre config
# dans data/fake/ ; les agents tournent sans écran (supervision + diagnostic).
set -euo pipefail
cd "$(dirname "$0")/.."
DIR=data/fake
mkdir -p "$DIR"

if [[ "${1:-}" == "stop" ]]; then
  for p in "$DIR"/*.pid; do [[ -f "$p" ]] && kill "$(cat "$p")" 2>/dev/null || true; rm -f "$p"; done
  echo "agents de test arrêtés"
  exit 0
fi

N="${1:-3}"
for i in $(seq -w 1 "$N"); do
  id="test-$i"
  conf="$DIR/$id.conf"
  if [[ ! -f "$conf" ]]; then
    token=$(./bin/server -c config/server.conf --add-agent "$id" | awk '/^  [0-9a-f]{64}$/ {print $1}')
    [[ -z "$token" ]] && { echo "échec de l'enrôlement de $id (existe déjà ?)"; continue; }
    cat > "$conf" <<EOF
server_host = 127.0.0.1
server_port = 5000
ca = certs/ca.crt
agent_id = $id
token = $token
ui = tty
EOF
  fi
  DISPLAY= ./bin/agent -c "$conf" --ui tty </dev/null >"$DIR/$id.log" 2>&1 &
  echo $! > "$DIR/$id.pid"
  echo "agent $id lancé (PID $!, journal $DIR/$id.log)"
done
