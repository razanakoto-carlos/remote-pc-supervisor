#!/usr/bin/env bash
# Lance un écran X11 de démonstration pour tester l'assistance à distance
# depuis une session Wayland (où la capture X11 de l'écran réel est impossible).
#
#   ./scripts/demo_display.sh [:2]
#
# - Xephyr (fenêtre visible) s'il est installé, sinon Xvfb (écran virtuel) ;
# - ouvre une application de démonstration dans cet écran ;
# - affiche la commande pour y lancer l'agent.
#
# Installation : sudo dnf install xorg-x11-server-Xephyr  (ou xorg-x11-server-Xvfb)
set -euo pipefail
DISP="${1:-:2}"

if command -v Xephyr >/dev/null; then
  echo "== Xephyr sur $DISP (fenêtre 1280x800)"
  Xephyr "$DISP" -screen 1280x800 -ac -br -noreset &
elif command -v Xvfb >/dev/null; then
  echo "== Xvfb sur $DISP (écran virtuel 1280x800, invisible localement)"
  Xvfb "$DISP" -screen 0 1280x800x24 -nolisten tcp &
else
  echo "Ni Xephyr ni Xvfb : sudo dnf install xorg-x11-server-Xephyr" >&2
  exit 1
fi
XPID=$!
sleep 1

# Une application à montrer pendant la démo (la première disponible).
for app in xterm gnome-text-editor gedit mousepad xclock xeyes; do
  if command -v "$app" >/dev/null; then
    DISPLAY="$DISP" GDK_BACKEND=x11 "$app" >/dev/null 2>&1 &
    echo "== Application de démonstration : $app"
    break
  fi
done

cat <<EOF

Écran de démonstration prêt sur $DISP (PID $XPID).
Lancez l'agent dans cet écran :

  DISPLAY=$DISP ./bin/agent -c config/agent.conf

Arrêt : kill $XPID
EOF
wait "$XPID"
