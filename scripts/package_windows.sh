#!/usr/bin/env bash
# Prépare le dossier (et le .zip) à copier sur un poste Windows.
#
#   ./scripts/package_windows.sh poste-win-01
#       enrôle le poste « poste-win-01 » et remplit sa configuration
#       (adresse du serveur, identifiant, jeton) : rien à modifier sur le poste.
#       Adresse écrite : « auto » (le poste cherche le serveur sur son réseau
#       local), puis les IP actuelles de cette machine en secours. Le paquet
#       marche donc aussi sur un autre réseau local, même si l'IP du serveur change.
#
#   ./scripts/package_windows.sh
#       paquet générique : config/agent.conf est à compléter à la main.
#
#   SERVER_HOST=192.168.1.10 ./scripts/package_windows.sh poste-win-01
#       force l'adresse du serveur écrite dans la configuration
#       (par défaut : « auto » puis les IP de cette machine).
#
#   FPS=2 JPEG_QUALITY=40 ./scripts/package_windows.sh poste-win-01
#       qualité réduite de l'écran partagé (connexion lente ou forfait mobile).
#       Par défaut : FPS=8 et JPEG_QUALITY=70.
#
# Résultat : dist/agent-windows-<id>/  et  dist/agent-windows-<id>.zip
# Le paquet contient le jeton secret du poste : ne le donnez qu'à ce poste.
set -euo pipefail
cd "$(dirname "$0")/.."

ID="${1:-}"
SYSROOT_BIN=/usr/x86_64-w64-mingw32/sys-root/mingw/bin
OBJDUMP=x86_64-w64-mingw32-objdump

if ! command -v x86_64-w64-mingw32-gcc >/dev/null; then
  echo "Compilateur Windows absent. Installez-le :" >&2
  echo "  sudo dnf install mingw64-gcc mingw64-openssl mingw64-libjpeg-turbo mingw64-winpthreads" >&2
  exit 1
fi
if [[ ! -f certs/ca.crt ]]; then
  echo "certs/ca.crt introuvable : lancez d'abord ./scripts/gen_certs.sh" >&2
  exit 1
fi

echo "== Compilation de l'agent Windows"
make --no-print-directory windows

NAME="agent-windows${ID:+-$ID}"
OUT="dist/$NAME"
rm -rf "$OUT" "dist/$NAME.zip"
mkdir -p "$OUT/config" "$OUT/certs"
cp bin/windows/agent.exe "$OUT/"
cp certs/ca.crt "$OUT/certs/"

# ---- DLL nécessaires (recherche récursive des dépendances) ----------------
echo "== Bibliothèques (DLL)"
queue=("$OUT/agent.exe")
while ((${#queue[@]})); do
  file="${queue[0]}"
  queue=("${queue[@]:1}")
  for dll in $($OBJDUMP -p "$file" | awk '/DLL Name:/ {print $3}'); do
    src=$(find "$SYSROOT_BIN" -maxdepth 1 -iname "$dll" -print -quit)
    [[ -z "$src" ]] && continue          # DLL fournie par Windows (kernel32, user32...)
    [[ -f "$OUT/$(basename "$src")" ]] && continue
    cp "$src" "$OUT/"
    echo "   $(basename "$src")"
    queue+=("$OUT/$(basename "$src")")
  done
done

# ---- Configuration ---------------------------------------------------------
if [[ -n "$ID" ]]; then
  [[ -x bin/server ]] || { echo "bin/server introuvable : lancez make" >&2; exit 1; }
  if [[ -n "${SERVER_HOST:-}" ]]; then
    HOST="$SERVER_HOST"
  else
    HOST="auto"
    for ip in $(hostname -I 2>/dev/null | tr ' ' '\n' | grep -v ':' | head -3); do HOST="$HOST, $ip"; done
  fi
  echo "== Enrôlement du poste « $ID »"
  TOKEN=$(./bin/server --add-agent "$ID" | awk '/token =/ {print $3}') || true
  [[ -n "$TOKEN" ]] || { echo "échec de l'enrôlement : nom déjà utilisé ? Choisissez-en un autre." >&2; exit 1; }
  PORT=$(awk -F= '/^[[:space:]]*agent_port/ {gsub(/[[:space:]]|#.*/, "", $2); print $2}' config/server.conf)
  cat > "$OUT/config/agent.conf" <<EOF
# Configuration de l'agent « $ID » (générée par package_windows.sh)
server_host = $HOST
server_port = ${PORT:-5000}
ca = certs/ca.crt
agent_id = $ID
token = $TOKEN
fps = ${FPS:-8}
jpeg_quality = ${JPEG_QUALITY:-70}
EOF
  chmod 600 "$OUT/config/agent.conf"
else
  HOST="(à compléter)"
  cp config/agent.conf.example "$OUT/config/agent.conf"
fi

# ---- Démarrage automatique (facultatif) ------------------------------------
cat > "$OUT/demarrage-automatique.bat" <<'EOF'
@echo off
rem Lance l'agent à chaque ouverture de session Windows (raccourci dans « Démarrage »).
rem Pour annuler : Windows+R, tapez  shell:startup  puis supprimez « Agent de supervision ».
powershell -NoProfile -Command "$s=(New-Object -ComObject WScript.Shell).CreateShortcut([Environment]::GetFolderPath('Startup')+'\Agent de supervision.lnk');$s.TargetPath='%~dp0agent.exe';$s.WorkingDirectory='%~dp0';$s.WindowStyle=7;$s.Save()"
echo L'agent demarrera automatiquement a la prochaine ouverture de session.
pause
EOF
sed -i 's/$/\r/' "$OUT/demarrage-automatique.bat"   # fins de ligne Windows

cat > "$OUT/LISEZMOI.txt" <<EOF
Agent de supervision - Windows
==============================

1. Double-cliquez sur agent.exe.
   Une fenêtre noire s'ouvre : c'est l'agent. Laissez-la ouverte (vous pouvez la réduire).
   Si Windows affiche « Windows a protégé votre ordinateur » :
   cliquez sur « Informations complémentaires » puis « Exécuter quand même ».
   Si le pare-feu demande l'autorisation : cliquez sur « Autoriser ».

2. Quand l'administrateur demande à voir votre écran, une fenêtre s'ouvre :
   Refuser / Voir seulement / Voir et contrôler.
   Pendant la session, un bandeau rouge en haut de l'écran permet de retirer le
   contrôle ou d'arrêter la session à tout moment.

3. Pour arrêter l'agent : fermez sa fenêtre noire (ou Ctrl+C dedans).

4. (Facultatif) Pour le lancer automatiquement à chaque démarrage :
   double-cliquez sur demarrage-automatique.bat.

Serveur : $HOST
EOF
sed -i 's/$/\r/' "$OUT/LISEZMOI.txt"

(cd dist && zip -qr "$NAME.zip" "$NAME")
echo
echo "== Terminé"
echo "   Dossier : $OUT"
echo "   Archive : dist/$NAME.zip   <- à copier sur le poste Windows (clé USB, partage...)"
[[ -z "$ID" ]] && echo "   Pensez à compléter config/agent.conf (server_host, agent_id, token)."
[[ -n "$ID" ]] && echo "   Le paquet contient le jeton secret de « $ID » : ne le donnez qu'à ce poste."
exit 0
