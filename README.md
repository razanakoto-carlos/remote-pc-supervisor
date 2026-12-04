<div align="center">

# Remote PC Supervisor

**Supervision et assistance à distance des postes d'un réseau local, écrites en C.**

![Langage](https://img.shields.io/badge/langage-C11-00599C?logo=c&logoColor=white)
![Serveur](https://img.shields.io/badge/serveur-Linux-FCC624?logo=linux&logoColor=black)
![Agents](https://img.shields.io/badge/agents-Linux%20%7C%20Windows-0078D6)
![TLS](https://img.shields.io/badge/TLS-%E2%89%A5%201.2-2E7D32)
![SQLite](https://img.shields.io/badge/base-SQLite%203-003B57?logo=sqlite&logoColor=white)

[Fonctionnalités](#fonctionnalités) ·
[Démarrage rapide](#démarrage-rapide) ·
[Architecture](#architecture) ·
[Sécurité](#sécurité) ·
[Tests](#tests) ·
[Guide utilisateur](GUIDE.md)

</div>

---

Des **agents** légers, installés sur chaque poste (Linux ou Windows), envoient leur état à un
**serveur central** au moyen d'un protocole binaire chiffré par TLS. L'administrateur pilote l'ensemble depuis une
**interface web HTTPS** : il suit l'état du parc en temps réel, lance des diagnostics et prend la main
sur un poste. Rien ne se passe sans le **consentement explicite** de l'utilisateur, et chaque
intervention est **tracée** en base.

> Le guide d'utilisation pas à pas (installation, enrôlement d'un poste Windows, dépannage) se trouve
> dans [GUIDE.md](GUIDE.md) (en anglais).

## Sommaire

- [Fonctionnalités](#fonctionnalités)
- [Démarrage rapide](#démarrage-rapide)
- [Configuration](#configuration)
- [Architecture](#architecture)
- [Sécurité](#sécurité)
- [API](#api)
- [Tests](#tests)
- [Agent Windows](#agent-windows)
- [Structure du projet](#structure-du-projet)
- [Limites connues et évolutions](#limites-connues-et-évolutions)
- [Composants tiers](#composants-tiers)

---

## Fonctionnalités

| Domaine | Ce que fait l'application |
|---|---|
| **Supervision** | Heartbeat toutes les 5 s. Un poste passe *hors ligne* après 15 s sans signal, ou dès la coupure TCP. Le tableau de bord se met à jour en temps réel (WebSocket) : état, dernier contact, CPU, RAM, disque, utilisateur connecté. |
| **Diagnostic** | À la demande : RAM disponible, swap, espace libre par point de montage, CPU (usage, charge, température), interfaces réseau, utilisateurs connectés, processus les plus gourmands. |
| **Assistance à distance** | L'administrateur demande l'accès. L'utilisateur choisit **Refuser**, **Voir seulement** ou **Voir et contrôler**. L'écran du poste s'affiche dans le navigateur ; la souris et le clavier sont transmis si le contrôle est accordé. Un bandeau **« Arrêter la session »** reste visible en permanence, et l'utilisateur peut retirer le contrôle à tout moment. |
| **Traçabilité** | Chaque intervention est enregistrée : poste, administrateur, motif, résultat du diagnostic (JSON), heures de demande, de début et de fin, statut, motif de fin, contrôle accordé ou non. S'y ajoutent un journal d'audit en ajout seul et un export CSV. |
| **Découverte automatique** | Avec `server_host = auto`, l'agent trouve le serveur sur le réseau local par diffusion UDP. Il continue de fonctionner quand l'IP du serveur change. |
| **Multiplateforme** | Serveur sous Linux. Agents Linux (X11) et Windows (Win32/GDI). L'agent Windows est compilé depuis Linux avec MinGW-w64. |

---

## Démarrage rapide

### 1. Prérequis

| Bibliothèque | Rôle | Utilisée par |
|---|---|---|
| OpenSSL (libssl, libcrypto) | TLS, PBKDF2, SHA-256, aléa | serveur, agent |
| SQLite 3 | base de traçabilité | serveur |
| libX11, libXext, libXtst | capture d'écran (MIT-SHM), injection d'entrées (XTest) | agent Linux |
| TurboJPEG | compression des images | agent Linux |
| GTK 3 | fenêtres de consentement | agent Linux (facultatif) |
| Node.js ≥ 22 | client du test de bout en bout | tests uniquement |

**Fedora**

```bash
sudo dnf install gcc make openssl-devel sqlite-devel \
                 libX11-devel libXext-devel libXtst-devel turbojpeg-devel gtk3-devel
# Pour tester l'assistance depuis une session Wayland :
sudo dnf install xorg-x11-server-Xephyr      # ou xorg-x11-server-Xvfb
```

**Debian / Ubuntu**

```bash
sudo apt install build-essential libssl-dev libsqlite3-dev \
                 libx11-dev libxext-dev libxtst-dev libturbojpeg0-dev libgtk-3-dev
```

Mongoose et cJSON sont embarqués dans le dépôt : ils n'ont pas besoin d'être installés.

### 2. Compilation

```bash
make            # bin/server et bin/agent
make server     # serveur seul
make agent      # agent seul
make test       # tests unitaires
make certs      # équivalent de ./scripts/gen_certs.sh
make windows    # agent Windows : bin/windows/agent.exe (compilation croisée)
make clean
```

Le Makefile détecte X11/TurboJPEG et GTK 3, et affiche ce qu'il a trouvé
(`agent : X11/TurboJPEG=oui GTK3=oui`). Sans ces bibliothèques, l'agent est tout de même compilé :
la supervision et le diagnostic fonctionnent, les demandes d'assistance sont refusées
(« capture indisponible ») et le consentement est demandé dans le terminal.

### 3. Mise en route du serveur

Toutes les commandes se lancent depuis la racine du dépôt.

```bash
# 1. Certificats : CA locale + certificat serveur (localhost, 127.0.0.1, IP de la machine)
./scripts/gen_certs.sh                       # noms supplémentaires : DNS:supervision.lan IP:192.168.1.10

# 2. Premier compte administrateur (mot de passe demandé, 10 caractères minimum)
./bin/server --add-admin admin admin

# 3. Enrôlement d'un poste : affiche son jeton secret, une seule fois
./bin/server --add-agent poste-01

# 4. Démarrage
./bin/server                                 # options : -c config/server.conf  -v (verbeux)
```

Commandes d'administration disponibles en console :

| Commande | Effet |
|---|---|
| `./bin/server --add-admin LOGIN ROLE` | crée un compte (`observateur`, `technicien` ou `admin`). Le mot de passe est lu sur le terminal ou dans `SUP_ADMIN_PASSWORD`. |
| `./bin/server --add-agent ID` | enrôle un poste et affiche son jeton |
| `./bin/server --revoke-agent ID` | révoque un poste (déconnexion immédiate) |
| `./bin/server --list-agents` | liste les postes enregistrés |

### 4. Installation d'un agent

Sur chaque poste, copier `bin/agent` et `certs/ca.crt`, puis créer `config/agent.conf` à partir de
[`config/agent.conf.example`](config/agent.conf.example). Renseigner `server_host`, `agent_id` et `token`.

```bash
./bin/agent -c config/agent.conf             # --ui auto | gtk | tty   -v (verbeux)
```

### 5. Accès à l'interface web

Ouvrir `https://<serveur>:8443`. Pour éviter l'avertissement du navigateur, importer `certs/ca.crt`
comme autorité de confiance (Firefox : *Paramètres → Vie privée et sécurité → Certificats → Importer*).

Les postes et les comptes se gèrent aussi depuis la page **Administration** (rôle `admin`).

| Rôle | Droits |
|---|---|
| `observateur` | tableau de bord, détail des postes |
| `technicien` | + diagnostic, assistance à distance, journal des interventions, export CSV |
| `admin` | + gestion des comptes, enrôlement et révocation des postes, journal d'audit |

---

## Configuration

Les chemins sont relatifs au dossier depuis lequel le programme est lancé.

**Serveur** : [`config/server.conf`](config/server.conf)

| Clé | Défaut | Description |
|---|---|---|
| `agent_bind` / `agent_port` | `0.0.0.0` / `5000` | écoute TCP+TLS des agents (et découverte UDP sur le même port) |
| `web_listen` | `https://0.0.0.0:8443` | interface web HTTPS + WebSocket |
| `cert` / `key` | `certs/server.*` | certificat du serveur |
| `db` / `schema` | `data/supervision.db` / `db/schema.sql` | base de traçabilité |
| `heartbeat_interval` / `heartbeat_timeout` | `5` / `15` s | période des heartbeats, délai avant « hors ligne » |
| `consent_timeout` | `60` s | délai laissé à l'utilisateur pour répondre |
| `web_session_idle` | `1800` s | inactivité avant déconnexion |
| `max_login_failures` / `lockout_seconds` | `5` / `300` s | verrouillage des comptes |

**Agent** : [`config/agent.conf.example`](config/agent.conf.example)

| Clé | Description |
|---|---|
| `server_host` | adresse du serveur, `auto`, ou liste ordonnée (`auto, 192.168.1.20, …`) |
| `server_port` / `server_name` | port TCP ; nom attendu dans le certificat (par défaut : `server_host`) |
| `ca` | autorité de certification du projet |
| `agent_id` / `token` | identité fournie à l'enrôlement |
| `fps` / `jpeg_quality` | cadence maximale et qualité des images (10–95) |
| `ui` | interface de consentement : `auto`, `gtk` ou `tty` |

> `config/agent.conf`, `certs/`, `data/` et `dist/` contiennent des secrets ou des données locales :
> ils sont exclus du dépôt par [`.gitignore`](.gitignore).

---

## Architecture

```
┌──────────────────────┐   HTTPS + WebSocket (TLS)   ┌──────────────────────────────────────────┐
│  NAVIGATEUR (admin)  │ ◄─────────── :8443 ───────► │           SERVEUR CENTRAL (C)            │
│  HTML/CSS/JS (web/)  │  API REST JSON, temps réel, │  thread principal : web.c (Mongoose)     │
│                      │  images JPEG, entrées       │  thread passerelle : agent_gateway.c     │
└──────────────────────┘                             │      ▲   bus.c (files + pipe de réveil)  │
                                                     │  registry.c (état mémoire, mutex)        │
                                                     │  remote_session.c (cycle de vie)         │
                                                     │  auth.c (comptes, rôles)  db.c (SQLite)  │
                                                     └───────────▲──────────────────────────────┘
                                   TCP + TLS :5000, protocole binaire (common/protocol.h)
                        ┌────────────────────────────┼────────────────────────────┐
                        ▼                            ▼                            ▼
                  ┌──────────┐                 ┌──────────┐                 ┌──────────┐
                  │ AGENT (C)│  thread réseau : connection.c, sysinfo.c, remote.c
                  │  poste 1 │  capture.c (X11 MIT-SHM + TurboJPEG), input.c (XTest)
                  └──────────┘  thread principal : ui_gtk.c / ui_tty.c (consentement)
```

**Pourquoi un serveur central ?** Un navigateur ne peut pas ouvrir une socket TCP brute vers un poste.
Le serveur sert donc d'intermédiaire : il parle TCP/TLS aux agents et HTTPS/WebSocket au navigateur.
Il centralise aussi l'authentification, les autorisations et la traçabilité.

**Deux threads, chacun propriétaire de ses sockets.** La passerelle gère toutes les connexions
d'agents dans une seule boucle `poll()` (sockets POSIX et OpenSSL non bloquant). Le module web tourne
dans la boucle d'événements Mongoose. Les deux threads ne partagent que :

- le **registre** des postes, protégé par un mutex ;
- deux **files de messages** (`bus.c`). Un pipe réveille `poll()` dès qu'un message est destiné à un agent.

### Protocole agent ↔ serveur

Chaque message commence par un en-tête de 8 octets en big-endian :
`version(1) | type(1) | réservé(2) | longueur(4)`. La charge utile fait au plus 8 Mo.
Les messages de contrôle sont en JSON ; les images (`FRAME`) sont des JPEG bruts.

| Type | Sens | Contenu |
|---|---|---|
| `HELLO` / `HELLO_OK` / `HELLO_FAIL` | A→S / S→A | identifiant + jeton ; période de heartbeat |
| `HEARTBEAT` | A→S | cpu, mem_used_pct, disk_free_pct, uptime, user |
| `DIAG_REQUEST` / `DIAG_RESPONSE` | S→A / A→S | `{req}` / `{req, data:{…}}` |
| `REMOTE_REQUEST` | S→A | session, admin, motif, délai |
| `REMOTE_ACCEPT` / `REMOTE_REFUSE` | A→S | contrôle accordé, taille d'écran / raison |
| `REMOTE_END` | ↔ | fin de session (raison) |
| `CONTROL_CHANGED` | A→S | l'utilisateur accorde ou retire le contrôle |
| `FRAME` / `FRAME_ACK` | A→S / S→A | image JPEG / accusé de réception (contrôle de flux) |
| `INPUT` | S→A | `{kind: move\|down\|up\|wheel\|keydown\|keyup, x, y, button, key}` |

**Découverte automatique.** Avec `server_host = auto`, l'agent diffuse en UDP, sur le port des agents
(5000), une demande de 64 octets. Le serveur répond avec son port TCP, dans une réponse plus courte que la
demande, ce qui empêche toute amplification. L'agent se connecte à l'adresse qui a répondu et vérifie le certificat
par le nom fixe `supervision-server` (ajouté par `gen_certs.sh`) au lieu d'une IP. Un faux serveur échoue
à la poignée de main TLS (CA épinglée) avant tout envoi du jeton (`common/discovery.c`).

**Contrôle de flux.** L'agent n'envoie l'image suivante qu'après l'accusé du *navigateur*, ou au bout
de 3 s. Un écran inchangé n'est pas renvoyé (empreinte FNV-1a des pixels).

### Déroulement d'une session d'assistance

```
Admin (web)            Serveur                           Agent / Utilisateur
  │ remote_request ──►  vérifie rôle ≥ technicien
  │                     intervention « en_attente » ──► REMOTE_REQUEST ──► fenêtre GTK
  │                                                                       [Refuser][Voir][Voir+Contrôler]
  │ ◄── active ──────  intervention « en_cours » ◄──── REMOTE_ACCEPT ◄──── l'utilisateur accepte
  │                     + diagnostic automatique joint                    bandeau « ARRÊTER »
  │ ◄══ JPEG ═════════════════════════════════════════ FRAME (≈8 img/s max)
  │ frame_ack ───────────────────────────────────────► FRAME_ACK
  │ input ──────────►  contrôle accordé ? ───────────► INPUT ──► revérifié par l'agent ──► XTest
  │ ◄── ended ───────  « terminee » + heure de fin ◄── REMOTE_END ◄─── clic sur « Arrêter »
```

---

## Sécurité

| Couche | Mesures |
|---|---|
| **Transport** | TLS ≥ 1.2 sur les deux canaux. L'agent n'accepte que le certificat signé par la CA du projet et vérifie le nom ou l'IP du serveur. |
| **Agents** | Jeton de 256 bits par poste. Le serveur n'en stocke que le SHA-256, comparé en temps constant. Révocation immédiate (déconnexion). 10 s maximum pour s'authentifier. Tout échec est tracé. |
| **Comptes** | PBKDF2-SHA256 (200 000 itérations, sel aléatoire). Verrouillage de 5 min après 5 échecs. Temps de réponse identique pour un identifiant inconnu (pas d'énumération). |
| **Sessions web** | Jeton aléatoire de 256 bits dans un cookie `HttpOnly; Secure; SameSite=Strict`. Expiration après 30 min d'inactivité, 12 h au maximum. Les WebSockets expirées sont fermées. |
| **Web** | Vérification de l'`Origin` (CSRF et détournement de WebSocket), `Content-Type: application/json` exigé, CSP stricte, `X-Frame-Options`, `nosniff`. Aucune insertion HTML côté client (`textContent` uniquement). |
| **Entrées** | Identifiants filtrés (`[A-Za-z0-9._-]`), requêtes SQL toujours paramétrées, messages réseau bornés à 8 Mo, événements d'entrée reconstruits par le serveur (champs et bornes contrôlés), export CSV protégé contre l'injection de formules. |
| **Poste utilisateur** | Rien sans consentement local. Le contrôle est une autorisation distincte et révocable. L'agent **revérifie** chaque événement d'entrée et relâche les touches en fin de session. Refus automatique au bout de 60 s. Aucune exécution de commande à distance. |
| **Traçabilité** | Triggers SQLite : les interventions ne peuvent pas être supprimées ; le journal d'audit ne peut être ni modifié ni effacé. |

---

## API

| Méthode | Route | Rôle min. |
|---|---|---|
| POST | `/api/login`, `/api/logout` | — |
| GET | `/api/me` · POST `/api/me/password` | observateur |
| GET | `/api/agents`, `/api/agents/{id}` | observateur |
| POST | `/api/agents/{id}/diagnostic` | technicien |
| GET | `/api/interventions?agent=&admin=&type=&status=&from=&to=&limit=` | technicien |
| GET | `/api/interventions/{id}`, `/api/interventions.csv` | technicien |
| POST | `/api/agents` (enrôlement), `/api/agents/{id}/revoke` | admin |
| GET/POST | `/api/admins`, POST `/api/admins/{login}/disable\|enable` | admin |
| GET | `/api/audit`, `/api/registered-agents` | admin |
| WS | `/ws` : `agents`, `diag`, `remote_state` (serveur → navigateur) ; `remote_request`, `remote_stop`, `input`, `frame_ack` (navigateur → serveur) ; images en binaire | session valide |

---

## Tests

```bash
make test                       # unitaires : protocole (en-têtes, fragmentation, 3 Mo, limites, corruption) + sécurité
./tests/e2e.sh                  # bout en bout : 35 vérifications avec Xvfb, 24 sans
./scripts/fake_agents.sh 10     # 10 agents simulés sur la machine (test de charge)
./scripts/fake_agents.sh stop
```

`tests/e2e.sh` s'exécute dans un dossier temporaire isolé, avec ses propres certificats, sa propre base et ses
propres ports (15000/18443). Il lance un serveur, un vrai agent et un agent au jeton invalide, puis un
client Node.js (≥ 22) qui joue le rôle du navigateur. Il vérifie :

- l'authentification, le cookie sécurisé, la CSP, la protection CSRF et les rôles ;
- les heartbeats, le diagnostic et le rejet de l'agent au jeton invalide ;
- les sessions : acceptation avec contrôle, image JPEG, entrées, retrait du contrôle, arrêt par
  l'utilisateur, refus, affichage seul, arrêt par l'administrateur ;
- la traçabilité complète, l'export CSV, la perte de connexion et le verrouillage de compte.

Le consentement de l'utilisateur est simulé par un tube nommé. Si `Xvfb` est installé (ou désigné par
`XVFB=/chemin/Xvfb`), la capture d'écran est également testée.

### Tester l'assistance sous Wayland

Wayland interdit à une application de capturer l'écran ou de simuler des entrées par X11. Pour une
démonstration locale, utilisez un écran X imbriqué :

```bash
./scripts/demo_display.sh :2                    # ouvre une fenêtre Xephyr 1280x800
DISPLAY=:2 ./bin/agent -c config/agent.conf     # l'agent partage cet écran
```

Pour une démonstration réaliste, utilisez des postes ou des VM en session **X11**
(« Plasma (X11) » ou « GNOME sur Xorg »).

---

## Agent Windows

Le serveur reste sous Linux. Les postes Windows utilisent `agent.exe`, compilé **depuis Linux** avec
MinGW-w64. Le protocole est identique : le serveur et l'interface web ne font aucune différence entre
un agent Linux et un agent Windows.

| Fonction | Linux | Windows |
|---|---|---|
| Réseau | sockets POSIX, `poll()`, tube de réveil | Winsock, `WSAPoll()`, socket UDP de réveil (`common/compat.h`) |
| Mesures | `/proc`, `statvfs`, `getifaddrs`, utmp | `GlobalMemoryStatusEx`, `GetDiskFreeSpaceEx`, `GetAdaptersAddresses`, WTS, Toolhelp32 |
| Capture | X11 MIT-SHM + TurboJPEG | GDI (`BitBlt` vers une DIB 32 bits, curseur dessiné) + libjpeg-turbo |
| Entrées | XTest | `SendInput` (texte en Unicode, raccourcis Ctrl/Alt en touches virtuelles) |
| Consentement | GTK 3 / terminal | fenêtres Win32 (demande + bandeau permanent) |

```bash
sudo dnf install mingw64-gcc mingw64-openssl mingw64-libjpeg-turbo mingw64-winpthreads
./scripts/package_windows.sh poste-win-01    # compile, enrôle le poste, crée dist/agent-windows-poste-win-01.zip
```

Le paquet contient `agent.exe`, les DLL nécessaires, `certs/ca.crt` et un `config/agent.conf` déjà rempli
(adresse du serveur, identifiant, jeton). Sur le poste, il suffit d'extraire l'archive et de double-cliquer sur `agent.exe`.
Les chemins relatifs partent du dossier de `agent.exe`. `demarrage-automatique.bat` ajoute un raccourci
dans le dossier « Démarrage » de l'utilisateur.

> ⚠️ Chaque paquet contient le jeton secret du poste : ne le diffusez pas et ne le versionnez pas.

---

## Structure du projet

```
.
├── Makefile
├── common/                  code partagé serveur + agent
│   ├── protocol.c/.h        en-tête binaire, types de messages
│   ├── conn.c/.h            connexion tamponnée non bloquante (TLS ou TCP)
│   ├── net_tls.c/.h         sockets TCP, contextes OpenSSL
│   ├── security.c/.h        PBKDF2, SHA-256, aléa, comparaison en temps constant
│   ├── kvconf.c/.h          lecture des fichiers « clé = valeur »
│   ├── discovery.c/.h       découverte automatique du serveur (UDP)
│   ├── compat.h             portabilité Linux / Windows des sockets
│   ├── log.c/.h
│   └── third_party/cJSON    (embarqué)
├── server/
│   ├── main.c               démarrage + commandes d'administration en console
│   ├── agent_gateway.c      thread passerelle (poll, TLS, HELLO, heartbeats)
│   ├── web.c                HTTPS, API REST, WebSocket, fichiers statiques
│   ├── remote_session.c     machine à états des sessions d'assistance
│   ├── registry.c           état en mémoire des postes
│   ├── bus.c                files inter-threads
│   ├── auth.c               comptes, verrouillage, sessions web, rôles
│   ├── db.c                 SQLite (traçabilité)
│   ├── config.c
│   └── third_party/mongoose (HTTP/WebSocket, embarqué)
├── agent/
│   ├── main.c
│   ├── connection.c         thread réseau, reconnexion automatique
│   ├── sysinfo.c            diagnostic (/proc, statvfs, getifaddrs, utmp)
│   ├── remote.c             session côté poste (consentement, images, entrées)
│   ├── capture.c            capture X11 (MIT-SHM) + compression TurboJPEG
│   ├── input.c              injection souris/clavier (XTest)
│   ├── ui.c, ui_gtk.c, ui_tty.c                              consentement (GTK 3 ou terminal)
│   ├── config.c
│   ├── sysinfo_win.c, capture_win.c, input_win.c, ui_win.c   version Windows
│   └── win/                 manifeste et ressources de agent.exe
├── web/                     interface d'administration (HTML/CSS/JS sans framework)
│   ├── login.html  index.html  poste.html  remote.html  journal.html  admin.html
│   ├── css/style.css
│   └── js/  common.js dashboard.js poste.js diag.js remote.js journal.js admin.js login.js
├── db/schema.sql            schéma SQLite (+ triggers d'intégrité)
├── config/                  server.conf, agent.conf.example
├── scripts/                 gen_certs.sh  demo_display.sh  fake_agents.sh  package_windows.sh
├── tests/                   test_protocol.c  test_security.c  e2e.sh  e2e.mjs
├── README.md                présentation technique (ce document)
└── GUIDE.md                 guide d'utilisation pas à pas (en anglais)
```

---

## Limites connues et évolutions

| Sujet | Limite actuelle | Piste d'évolution |
|---|---|---|
| **Wayland** | La capture passe par X11 : sur une session Wayland native, seules les fenêtres XWayland seraient visibles. | PipeWire + xdg-desktop-portal, en ne remplaçant que `capture.c` et `input.c`. |
| **Curseur (Linux)** | Le pointeur du poste n'apparaît pas dans l'image (`XGetImage` ne le capture pas) ; le navigateur affiche son propre curseur. | Extension XFixes. |
| **Clavier** | Les touches sont transmises par caractère (`KeyboardEvent.key`) puis converties en keysym X11 ; un caractère absent de la disposition du poste est ignoré. | — |
| **Images** | Une image JPEG complète est envoyée à chaque changement (≈ 50–150 Ko en 1080p). Ce débit convient à un réseau local. | N'envoyer que les zones modifiées (tuiles). |
| **Agent Windows** | Premier test réussi sur un vrai poste Windows (via Tailscale) ; la recette complète sur réseau local reste à mener. Seul l'écran principal est pris en charge. Le bureau sécurisé (UAC, verrouillage) et les fenêtres lancées en administrateur ne sont pas accessibles à un programme utilisateur. | — |
| **Sessions** | Une seule session d'assistance par poste et par onglet administrateur. | — |

---

## Composants tiers

| Composant | Version | Licence | Emplacement |
|---|---|---|---|
| [Mongoose](https://github.com/cesanta/mongoose) | 7.24 | GPL-2.0-only ou commerciale | `server/third_party/` |
| [cJSON](https://github.com/DaveGamble/cJSON) | 1.7.19 | MIT | `common/third_party/` |

OpenSSL, SQLite, X11, TurboJPEG et GTK 3 sont liés dynamiquement depuis le système.
