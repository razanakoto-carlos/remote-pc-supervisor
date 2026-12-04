#!/usr/bin/env bash
# Génère une autorité de certification (CA) locale et le certificat TLS du serveur.
#
#   ./scripts/gen_certs.sh                         # localhost + 127.0.0.1 + IP locales
#   ./scripts/gen_certs.sh DNS:supervision.lan IP:192.168.1.10
#
# Relancer le script garde la même CA : les agents déjà installés restent valides.
#
# Fichiers produits dans certs/ (ou dans $CERT_DIR) :
#   ca.key      clé de la CA (à garder secrète, hors des postes)
#   ca.crt      certificat de la CA (à copier sur chaque agent ; à importer
#               dans le navigateur pour éviter l'avertissement HTTPS)
#   server.key  clé privée du serveur
#   server.crt  certificat du serveur signé par la CA
set -euo pipefail
cd "$(dirname "$0")/.."
D="${CERT_DIR:-certs}"
mkdir -p "$D"
chmod 700 "$D"

# « supervision-server » : nom fixe vérifié par les agents en mode « auto »
# (adresse découverte sur le réseau) : le certificat reste valable si l'IP change.
SAN="DNS:localhost,DNS:supervision-server,IP:127.0.0.1"
for ip in $(hostname -I 2>/dev/null || true); do
  [[ "$ip" == *:* ]] && continue   # IPv6 ignorées par défaut
  SAN="$SAN,IP:$ip"
done
SAN="$SAN,DNS:$(hostname)"
for extra in "$@"; do SAN="$SAN,$extra"; done

if [[ ! -f "$D/ca.key" ]]; then
  echo "== Création de la CA locale"
  openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out "$D/ca.key"
  openssl req -x509 -new -key "$D/ca.key" -sha256 -days 3650 \
    -subj "/CN=Supervision - CA locale" \
    -addext "basicConstraints=critical,CA:TRUE" \
    -addext "keyUsage=critical,keyCertSign,cRLSign" \
    -out "$D/ca.crt"
fi

echo "== Certificat serveur pour : $SAN"
openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out "$D/server.key"
openssl req -new -key "$D/server.key" -subj "/CN=supervision-server" -out "$D/server.csr"
cat > "$D/server.ext" <<EOF
basicConstraints=CA:FALSE
keyUsage=critical,digitalSignature,keyEncipherment
extendedKeyUsage=serverAuth
subjectAltName=$SAN
EOF
openssl x509 -req -in "$D/server.csr" -CA "$D/ca.crt" -CAkey "$D/ca.key" -CAcreateserial \
  -days 825 -sha256 -extfile "$D/server.ext" -out "$D/server.crt"
rm -f "$D/server.csr" "$D/server.ext"
chmod 600 "$D"/*.key

echo "== Terminé"
openssl x509 -in "$D/server.crt" -noout -subject -ext subjectAltName
