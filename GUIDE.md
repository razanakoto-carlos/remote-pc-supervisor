# User Guide: Remote Supervision & Assistance

This guide explains **what the application can do** and **how to launch and use it**. The server runs on Linux (tested on Fedora 43, KDE Plasma). The PCs you supervise can be Linux or Windows.

For the internal design (architecture, protocol, security), see [README.md](README.md) (in French).

---

## Quick start

Everything is already compiled and all packages are installed on this PC. Open the VS Code terminal (`` Ctrl+` ``).

**Once:**

```bash
cd /media/Data/Learning/Programmation_Informatique/M2/Quizz/supervision
./scripts/gen_certs.sh                     # 1. create the certificates
./bin/server --add-admin admin admin       # 2. create your login (password: 10+ characters)
sudo firewall-cmd --add-port=5000/tcp --add-port=8443/tcp --permanent && sudo firewall-cmd --reload   # 3. let other PCs connect
./scripts/package_windows.sh poste-win-01  # 4. (optional) make the zip for a Windows PC
```

**Every time:**

```bash
./bin/server
```

Then open **https://localhost:8443** in your browser and log in.

- To supervise **this PC** too, see section 3 (steps 3–4) and section 4.
- To add a **Windows PC**, see section 8.

### Ready-made test: a Windows laptop on the same network

The zip **`dist/agent-windows-portable-01.zip`** is ready for this test. It **finds the server by itself** on the local network, so it works even if your Linux PC gets a different IP on that network. Normal screen quality.

**On the Linux PC:**
1. Connect to the Wi-Fi you'll use for the test.
2. Start the server:
   ```bash
   cd /media/Data/Learning/Programmation_Informatique/M2/Quizz/supervision
   ./bin/server -v
   ```
   You should see `découverte automatique active (UDP 5000)`.
3. Open **https://localhost:8443** and log in.

**On the Windows laptop:**
4. Connect to **the same Wi-Fi**.
5. Copy `agent-windows-portable-01.zip` onto it, right-click → **Extract All**.
6. Double-click **`agent.exe`**. If needed: **More info → Run anyway**, then **Allow**.
7. The black window should show:
   ```
   serveur trouvé automatiquement : 192.168.x.x:5000
   connecté à 192.168.x.x:5000 (TLSv1.3)
   authentifié auprès du serveur (heartbeat toutes les 5 s)
   ```
8. The laptop appears on the dashboard as **portable-01**. Then follow the **checklist in section 8**.

**If it shows `aucun serveur trouvé` (no server found):** the two PCs can't see each other.
- Check that both are on **the same Wi-Fi**.
- Some networks (school, guest Wi-Fi) **block devices from talking to each other**. Use your **phone's hotspot** for both PCs, or **Tailscale** (section 8).

### Project status (December 2026)

| Part | Status |
|---|---|
| Server, web interface, Linux agent | ✅ Compiled with no warnings, unit tests pass, tested live on this PC (connection, dashboard, diagnostic, clean stop). |
| Windows agent (`agent.exe`) | ✅ Compiles with no warnings; the zip package is created correctly. ✅ **First test on a real Windows PC worked** (through Tailscale, December 4, 2026). ⏳ Still to do: the full checklist on a local network (section 8). |
| Automatic server discovery (`server_host = auto`) | ✅ Tested on this PC with the Linux agent: it finds the server, connects, and logs in, even when the first address in the list is unreachable. ⏳ Not yet tested from a Windows PC. |

---

## 1. What the app does

An administrator watches all the computers ("postes") of a local network from a **web browser**, and can help their users remotely.

| Feature | What you get |
|---|---|
| **Supervision** | A live dashboard of every PC: online/offline status, last contact time, CPU, RAM, free disk space, logged-in user. Each PC sends a "heartbeat" every 5 s. A PC is marked offline after 15 s of silence. |
| **Diagnostic** | On demand, for one PC: available RAM, swap, free space per disk, CPU usage/load/temperature, network interfaces, logged-in users, the most resource-hungry processes. |
| **Remote assistance** | The admin asks to see a PC's screen. The user on that PC chooses **Refuse / View only / View and control**. The admin then sees the screen in the browser and, if allowed, can use the mouse and keyboard. The user can take back control or stop the session at any time. |
| **Traceability** | Every intervention is saved in a database: which PC, which admin, the reason, the diagnostic result, start and end times, and how it ended. It can be filtered and exported as CSV. An audit log records every admin action. |

---

## 2. How it is built (why it's not just "one program")

In your earlier C projects you had one `.c` file, compiled with `gcc`, and ran the result. This project has **two programs** that talk to each other over the network:

```
   Browser (admin)  ──HTTPS :8443──►  bin/server  ◄──TLS :5000──  bin/agent      (Linux PCs)
                                       (Linux)     ◄──TLS :5000──  agent.exe      (Windows PCs)
```

- **`bin/server`**: the central server, on Linux. It serves the web interface, stores the history, and relays everything.
- **`bin/agent`** / **`agent.exe`**: runs on each PC you want to supervise, Linux or Windows. It sends measurements and shares the screen when the user agrees.

### Compiling: `make` instead of `gcc`

There are about 30 `.c` files and several libraries, so typing the `gcc` command by hand would be very long. The [Makefile](Makefile) does it for you: `make` runs `gcc` on every file and links the result.

```bash
cd supervision
make            # builds bin/server and bin/agent (calls gcc for you)
make test       # builds and runs the unit tests
make windows    # builds the Windows agent bin/windows/agent.exe (see section 8)
make clean      # deletes build/, build-win/ and bin/
```

> **On this PC the programs are already compiled** in `bin/` and `bin/windows/`. You can skip `make` and go straight to section 3.
>
> The packages below are **already installed on this PC**. On another Linux PC, install them once before running `make`:
>
> ```bash
> sudo dnf install gcc make openssl-devel sqlite-devel \
>                  libX11-devel libXext-devel libXtst-devel turbojpeg-devel gtk3-devel \
>                  xorg-x11-server-Xephyr \
>                  mingw64-gcc mingw64-openssl mingw64-libjpeg-turbo mingw64-winpthreads
> ```
>
> The last line (`mingw64-…`) is only needed for the Windows agent.
>
> When `make` runs, the line `agent : X11/TurboJPEG=oui GTK3=oui` tells you that screen sharing and the consent window were enabled.

---

## 3. First-time setup (do this once)

Run **every command from the `supervision/` folder**. The config files use paths relative to it.

```bash
cd /media/Data/Learning/Programmation_Informatique/M2/Quizz/supervision
```

### Step 1: Create the TLS certificates

```bash
./scripts/gen_certs.sh
```

This creates a `certs/` folder with a small private certificate authority (`ca.crt`) and the server's certificate. All traffic is encrypted.

### Step 2: Create your admin account

```bash
./bin/server --add-admin admin admin
```

The first `admin` is the login and the second is the role. You are asked for a password (**10 characters minimum**). This creates the database in `data/supervision.db`.

Available roles: `observateur` (view only), `technicien` (diagnostic + remote assistance), `admin` (everything).

### Step 3: Register ("enroll") a PC

```bash
./bin/server --add-agent poste-01
```

It prints a secret **token**. It is shown **only once**, so copy it now:

```
Poste 'poste-01' enregistré. Jeton (affiché une seule fois) :
  60a64b66...d5f
```

### Step 4: Configure the agent

```bash
cp config/agent.conf.example config/agent.conf
```

Edit `config/agent.conf` and set:

```ini
server_host = 127.0.0.1        # IP of the server (127.0.0.1 if it's this same PC), or "auto" to find it on the network
agent_id    = poste-01         # the ID from step 3
token       = 60a64b66...d5f   # the token from step 3
```

Setup is done. Next time, start directly at section 4.

---

## 4. Launching the app (every time)

You need **two terminals** (both in `supervision/`) and a **browser**.

**Terminal 1: start the server**

```bash
./bin/server            # add -v for more detailed logs
```

You should see:

```
passerelle agents en écoute sur 0.0.0.0:5000 (TLS)
interface web disponible sur https://0.0.0.0:8443
```

**Terminal 2: start the agent**

```bash
./bin/agent -c config/agent.conf
```

You should see `authentifié auprès du serveur (heartbeat toutes les 5 s)`.

**Browser:** open **https://localhost:8443** and log in with the account from step 2.

> **Security warning in the browser?** That's normal, because the certificate comes from your own private authority. Either click *Advanced → Accept the risk*, or import `certs/ca.crt` once in Firefox: *Settings → Privacy & Security → Certificates → View Certificates → Authorities → Import*, then tick "Trust this CA to identify websites".

**To stop:** press `Ctrl+C` in each terminal.

### Testing remote assistance on this PC (Wayland)

This PC runs a **Wayland** session. For security reasons, Wayland doesn't let a program capture the screen or simulate the mouse. Supervision and diagnostic still work, but screen sharing doesn't. The workaround is a "nested" X11 screen inside a window:

```bash
sudo dnf install xorg-x11-server-Xephyr     # once (already installed on this PC)

# Terminal 2 (instead of the normal agent command):
./scripts/demo_display.sh :2                # opens a 1280x800 window (a second, X11 screen)

# Terminal 3:
DISPLAY=:2 ./bin/agent -c config/agent.conf # the agent shares that window
```

The consent dialog and the shared screen are then inside the Xephyr window. For a real demo, use PCs or virtual machines logged into an **X11** session ("Plasma (X11)" or "GNOME on Xorg").

### Supervising other PCs on the network

1. On the server, run `./scripts/gen_certs.sh` **before** enrolling, so the certificate includes the server's IP. You can add one explicitly: `./scripts/gen_certs.sh IP:192.168.1.10`.
2. Enroll each PC (`--add-agent poste-02`, or from the *Administration* web page).
3. Copy `bin/agent` and `certs/ca.crt` to the PC, keeping the same layout (`bin/`, `certs/`, `config/`).
4. Create its `config/agent.conf` with `server_host = <server IP>`, its own `agent_id` and `token`.
5. Open ports **5000** (agents) and **8443** (web) in the server's firewall:
   ```bash
   sudo firewall-cmd --add-port=5000/tcp --add-port=8443/tcp --permanent && sudo firewall-cmd --reload
   ```

---

## 5. Using the web interface

The interface is in French. Labels are quoted below with their meaning.

### Dashboard: *Postes du réseau* (supervision)

The home page lists every PC with its state (online/offline), hostname, IP, OS, current user, CPU, RAM used, free disk space and last contact. **It updates live** without reloading. Click a PC to open its detail page.

### PC detail page: diagnostic

- **Identification** and **Dernières mesures** ("latest measurements") show the latest heartbeat data.
- Click **Lancer un diagnostic** ("run a diagnostic") to get fresh, detailed measurements: memory, swap, each disk, CPU, network, users, top processes.
- **Historique des interventions** lists past interventions on this PC.

*Requires the `technicien` or `admin` role.*

### Remote assistance: *Assistance à distance*

1. From a PC's page, open remote assistance.
2. Click **Demander l'accès à l'écran** ("request screen access"), type a **reason** (*Motif*, saved in the log), then **Envoyer la demande** ("send request").
3. **On the PC**, the user sees a dialog *Demande d'assistance à distance* with three buttons:
   - **Refuser**: refuse
   - **Voir seulement**: view only (the admin sees the screen but can't act)
   - **Voir et contrôler**: view and control (the admin can use the mouse and keyboard)

   Without an answer, the request is refused automatically after 60 s.
4. The screen appears in the browser. Use **Plein écran** for full screen. If control was granted, click and type on the image to act on the PC.
5. During the session, the user sees a red banner *Assistance à distance en cours* with:
   - a checkbox **Autoriser le contrôle souris/clavier** to give or take back control at any time;
   - a button **Arrêter la session** to end the session immediately.
6. The admin can end it with **Terminer la session**.

If the agent was started without a graphical session (`--ui tty`), the user answers in the terminal instead: `v` = view, `c` = control, `n` = no. During the session, `s` = stop and `c` = toggle control.

*Requires the `technicien` or `admin` role.*

### *Journal des interventions* (traceability)

All diagnostics and assistance sessions, with PC, admin, type, reason, start, end, duration, whether control was granted, status (pending / in progress / finished / refused / failed) and why it ended.

- Filter by PC, admin, type, status and date range, then click **Filtrer**.
- Export the list as **CSV** (opens in Excel or LibreOffice).

Records **cannot be deleted**, by design: the database refuses it.

### *Administration* (admin role only)

- **Enrôler un poste**: register a new PC and get its token (same as `--add-agent`).
- **Créer un compte**: create users with a role.
- **Postes enregistrés**: list of PCs, revoke a PC (it's disconnected immediately).
- **Comptes**: enable or disable accounts.
- **Mon mot de passe**: change your password.
- **Journal d'audit**: the last 200 security events (logins, failures, enrollments…).

### Roles summary

| Role | Can do |
|---|---|
| `observateur` | Dashboard and PC details |
| `technicien` | + diagnostic, remote assistance, intervention log, CSV export |
| `admin` | + accounts, enroll/revoke PCs, audit log |

---

## 6. Useful command-line tools

```bash
./bin/server --list-agents              # list registered PCs
./bin/server --revoke-agent poste-01    # revoke a PC
./bin/server --add-admin bob technicien # add another user
./bin/server -c other.conf              # use another config file
./bin/agent --ui tty                    # consent in the terminal instead of a window
./bin/agent -v                          # verbose logs
```

Server settings (ports, timeouts, lockout…) are in [config/server.conf](config/server.conf).

---

## 7. Tests and demo helpers

```bash
make test                     # unit tests (protocol + security)
./tests/e2e.sh                # full end-to-end test (needs Node.js ≥ 22; installed here)
./scripts/fake_agents.sh 10   # simulate 10 PCs on this machine (the server must be running)
./scripts/fake_agents.sh stop # stop them
```

`e2e.sh` uses its own temporary folder and ports (15000/18443), so it doesn't touch your data.

---

## 8. Running it on another computer

### A Linux PC with nothing installed

The files in `bin/` were compiled on this Fedora PC and may not run on another distribution. The safe method is to copy the **source** and compile it there.

1. Copy the `supervision/` folder to the PC (USB key, `scp`, git…). You can leave out `build/`, `bin/`, `data/` and `certs/`.
2. Open a terminal:
   - **Fedora / KDE**: `Ctrl+Alt+T` or search "Konsole" in the menu.
   - **Ubuntu / GNOME**: `Ctrl+Alt+T` or search "Terminal".
3. Install the compiler and libraries:
   ```bash
   # Fedora
   sudo dnf install gcc make openssl-devel sqlite-devel \
                    libX11-devel libXext-devel libXtst-devel turbojpeg-devel gtk3-devel
   # Debian / Ubuntu
   sudo apt install build-essential pkg-config libssl-dev libsqlite3-dev \
                    libx11-dev libxext-dev libxtst-dev libturbojpeg0-dev libgtk-3-dev
   ```
4. Compile, then follow section 3:
   ```bash
   cd supervision
   make
   ```

If this PC is **only an agent** (the server runs elsewhere), don't create certificates or accounts on it. Copy `certs/ca.crt` from the server and write its `config/agent.conf` (section 4, "Supervising other PCs").

### A Windows PC

The **server stays on Linux** (your PC). Windows PCs get their own agent, **`agent.exe`**. You build it on your Linux PC, and nothing needs to be installed on the Windows PC.

Windows PCs appear on the same dashboard as Linux PCs. Diagnostic, screen sharing and remote control work the same way. On Windows, the admin also sees the mouse pointer in the shared screen.

#### On your Linux PC (the server)

**Step 1. Install the Windows compiler** (only once; **already installed on this PC**):

```bash
sudo dnf install mingw64-gcc mingw64-openssl mingw64-libjpeg-turbo mingw64-winpthreads
```

**Step 2. Make the package for one Windows PC.** Give the PC a name, for example `poste-win-01`:

```bash
./scripts/package_windows.sh poste-win-01
```

This one command:
- compiles `agent.exe`;
- registers the PC on the server and creates its secret token;
- writes its config, so the PC **finds the server by itself** on the local network (`auto`), with your current IP addresses as a backup;
- puts everything in **`dist/agent-windows-poste-win-01.zip`**.

> The zip contains this PC's secret token. Give it only to that PC.
>
> The line written in the config looks like `server_host = auto, 192.168.43.77, 100.85.62.7`. The agent tries each one in order:
> - **`auto`**: it asks the local network "where is the server?" and the server answers. This works on any local network, even if the server's IP has changed.
> - then the IP addresses your PC had when you made the zip, as a backup (for example the Tailscale address).
>
> To write something else, choose it yourself: `SERVER_HOST=192.168.1.10 ./scripts/package_windows.sh poste-win-01`
>
> On a slow connection or a mobile data plan, lower the screen-sharing quality (default: `FPS=8`, `JPEG_QUALITY=70`):
> `FPS=2 JPEG_QUALITY=40 ./scripts/package_windows.sh poste-win-01`
> This uses about 5 times less data. On a PC that already has the agent, change the `fps` and `jpeg_quality` lines in `config\agent.conf` instead.

> ⚠️ **One zip = one PC.** Each zip contains one PC name and one secret token. **Don't copy the same zip to several PCs.** They would all present themselves as the same PC, and the server keeps only the latest connection: the PCs keep kicking each other off, and the dashboard shows a single PC that flickers.
>
> For several PCs, make one zip each, with a different name. A loop does it in one go, for example for 10 PCs:
>
> ```bash
> for i in 01 02 03 04 05 06 07 08 09 10; do ./scripts/package_windows.sh poste-win-$i; done
> ```
>
> You get `dist/agent-windows-poste-win-01.zip` … `poste-win-10.zip`. Put each one on a different PC.

**Zips already made on this PC** (in `dist/`). All use `auto, 192.168.43.77, 100.85.62.7`:

| Zip | Use | Screen quality |
|---|---|---|
| `agent-windows-portable-01.zip` | **Laptop test on the same network** (see "Ready-made test" at the top) | Normal (8 images/s, 70) |
| `agent-windows-poste-win-01.zip` | First real Windows PC | Low (2 images/s, 40) |
| `agent-windows-test-win-01.zip` | Test only | Low |
| `agent-windows-test-win-02.zip` | Test only | Low |
| `agent-windows-test-win-03.zip` | Test only | Low |

When the tests are finished, you can remove the test PCs: `./bin/server --revoke-agent test-win-01` (same for 02 and 03), or use the *Administration* page. A revoked name can't be used again.

**Step 3. Open the firewall** on your Linux PC so other PCs can connect (only once):

```bash
sudo firewall-cmd --add-port=5000/tcp --add-port=8443/tcp --permanent && sudo firewall-cmd --reload
```

**Step 4. Start the server**: `./bin/server`.

#### On the Windows PC

1. **Copy the zip** to the Windows PC (USB key, shared folder, email…).
2. **Right-click the zip → Extract All**.
3. Open the folder and **double-click `agent.exe`**.
   - If Windows shows *"Windows protected your PC"*: click **More info → Run anyway**. (This happens because the program isn't signed by a known publisher.)
   - If the firewall asks: click **Allow**.
4. A black window opens. That's the agent. **Leave it open** (you can minimize it).
5. The PC appears on the dashboard within a few seconds.

**Optional:** double-click **`demarrage-automatique.bat`** to start the agent automatically each time the user logs in.

**To stop the agent:** close its black window.

#### What the Windows user sees

When the admin asks for the screen, a window opens with **Refuser / Voir seulement / Voir et contrôler**, just like on Linux. During the session, a **red banner at the top of the screen** lets the user remove control or click **Arrêter la session**.

#### Limits on Windows

- Only the **main screen** is shared if the PC has several monitors.
- When the PC is **locked**, or a Windows **"Do you want to allow…" (UAC)** window is open, the image pauses. Windows doesn't let normal programs see those screens.
- The admin **can't control windows opened "as administrator"** on the PC. Windows blocks this for security.
- There is no load average or CPU temperature in the diagnostic. Windows doesn't provide them simply.
- The agent works on Windows 10 and 11 (64-bit).

#### How many PCs can I supervise?

| Limit | Value | Where it comes from |
|---|---|---|
| **PCs connected at the same time** | **1024** (Windows and Linux combined) | `MAX_SLOTS 1024` in [server/agent_gateway.c](server/agent_gateway.c) |
| PCs registered in the database | No fixed limit | The list grows as needed |
| Admins logged in at the same time | 256 | `MAX_SESSIONS 256` in [server/auth.c](server/auth.c) |

To go above 1024, change `MAX_SLOTS` and recompile with `make`.

In practice:
- **Supervision is very light.** Each PC sends a small message every 5 seconds, so hundreds of PCs are no problem for the server or the network.
- **Screen sharing is what's heavy.** One session sends about 0.5 to 1 MB per second while the screen changes. A few sessions at once are fine on a local network; dozens at once would saturate it.

This hasn't been tested with hundreds of real PCs. To see the dashboard under load without real PCs, start the server, then:

```bash
./scripts/fake_agents.sh 50     # 50 simulated PCs on this machine
./scripts/fake_agents.sh stop   # remove them
```

#### If your server's IP address changes

**With the zips made by `package_windows.sh`: nothing to do.** Their config starts with `auto`: the agent finds the server on the local network wherever it is, and checks the certificate against a fixed name (`supervision-server`) instead of an IP. Just start the server.

**Only if you wrote a fixed IP yourself** (for example `server_host = 192.168.43.77` with nothing else):

1. **On the server:** run `./scripts/gen_certs.sh`, then restart the server. This adds the new IP to the server certificate. The certificate authority (`ca.crt`) stays the same, so the PCs keep trusting the server.
2. **On each PC:** in `config\agent.conf`, change the `server_host` line to the new IP, or simply to `auto`, then restart `agent.exe`.

To see your current IP: `hostname -I`.

#### Checklist for the first test on a real Windows PC

Go through these in order and note what happens:

| # | Test | Expected result |
|---|---|---|
| 1 | Double-click `agent.exe` | Black window with `connecté à …` then `authentifié auprès du serveur`. |
| 2 | Dashboard in the browser | The PC is **online** with its name, Windows version, CPU, RAM, disk and user. |
| 3 | PC page → **Lancer un diagnostic** | Memory, disks (C:, D:…), network cards, users and top processes are shown. |
| 4 | **Demander l'accès à l'écran** | The Windows PC shows the window *Demande d'assistance à distance* with a countdown. |
| 5 | Click **Voir seulement** | The Windows screen appears in the browser, with the mouse pointer. A red banner is at the top of the Windows screen. |
| 6 | New session, click **Voir et contrôler** | From the browser you can move the mouse, click, and type text (try accents like `é` and `@`) and `Ctrl+C` / `Ctrl+V`. |
| 7 | On Windows, untick **Autoriser le contrôle** | The browser can only watch, not act. |
| 8 | On Windows, click **Arrêter la session** | The session ends on both sides, and a message appears on Windows. |
| 9 | **Journal des interventions** | Every test above is recorded with start and end times. |
| 10 | Close the black window | The PC goes **offline** on the dashboard. |

**If something fails, keep:**
- the text in the agent's black window: select it with the mouse and press `Ctrl+C`, or just take a screenshot (`Windows+Shift+S`);
- the server's messages (start it with `./bin/server -v` for more detail);
- the test number that failed.

That's enough to find and fix the problem.

**Optional first check without a Windows PC:** install Wine (`sudo dnf install wine`), which runs Windows programs on Linux. Then run `wine agent.exe` inside the extracted folder. It can show start-up and connection problems early. It doesn't replace the real test, because Wine imitates Windows and isn't exact for screen capture and windows.

#### When the two PCs aren't on the same network: Tailscale

If the PCs can't see each other (for example, the Linux PC is on a phone's Wi-Fi hotspot and the Windows PC on the same phone's **USB** sharing, which are two separate networks), you can link them through the internet with **Tailscale**. It's a free program that gives each PC a fixed address like `100.x.y.z`.

1. **Linux:** `curl -fsSL https://tailscale.com/install.sh | sh`, then `sudo tailscale up` (open the link and sign in), then `tailscale ip -4` to see the address.
2. **Windows:** install Tailscale from tailscale.com/download and sign in with **the same account**.
3. **Linux:** `./scripts/gen_certs.sh`, then restart the server. This adds the Tailscale address to the certificate.
4. **Windows:** the Tailscale address must be in the `server_host` list in `config\agent.conf`. Zips made **while Tailscale is running** on the Linux PC already include it.

On this PC the Tailscale address is **100.85.62.7**, and all the zips in `dist/` include it. They try `auto` first (local network), then the local IP, then Tailscale.

⚠️ Through a phone, screen sharing uses a lot of **mobile data**. Keep `fps = 2` and `jpeg_quality = 40` (already set in the zips in `dist/`).

**Switching back to a real local network** (both PCs on the same Wi-Fi or box): nothing to change, `auto` finds the server. Only raise the quality again in `config\agent.conf` (`fps = 8`, `jpeg_quality = 70`), since there's no mobile data cost on a local network.

#### Other ways to use Windows

- **Just a browser:** from any Windows PC, open `https://<server-ip>:8443` to use the admin web page. Nothing to install.
- **Run the server on Windows:** the server only exists for Linux. Use WSL (`wsl --install -d Ubuntu` in an admin PowerShell, then follow the "Linux PC" steps inside Ubuntu) or a Linux virtual machine.

---

## 9. Troubleshooting

| Problem | Fix |
|---|---|
| `make` fails with `sqlite3.h: No such file` | The dev packages are missing (section 2). Already installed on this PC; this happens on another PC. |
| Server says the address is already in use | Another server is still running. Stop it (`Ctrl+C`, or `pkill -x server`). |
| Agent can't connect / certificate error | Check `server_host` in `agent.conf`, and that `certs/ca.crt` is the one from the server. For another PC, regenerate certs with its IP (section 4). |
| Agent rejected by the server | Wrong `agent_id` or `token`, or the PC was revoked. Lost the token? Revoke it and enroll under a new ID. |
| Assistance refused with "capture indisponible" | The agent can't capture the screen: Wayland session, or agent built without X11. Use the Xephyr method (section 4). |
| Account locked | 5 wrong passwords lock the account for 5 minutes. Wait. |
| Logged out automatically | Sessions expire after 30 min of inactivity. |
| Commands can't find files | Run everything from the `supervision/` folder. |
| `package_windows.sh` says the compiler is missing | Install the `mingw64-…` packages (section 8, Windows step 1). |
| Agent says `aucun serveur trouvé sur le réseau local` (no server found) | The server isn't started, or the two PCs aren't on the same network, or the network blocks devices from talking to each other (school/guest Wi-Fi). Use a phone hotspot for both PCs, or Tailscale. |
| Windows agent says "serveur injoignable" | Wrong IP in `config\agent.conf`, server not started, or the firewall ports 5000/8443 aren't open on the server. |
| Windows agent shows a certificate error | The server's certificate doesn't contain the IP written in the config. Run `./scripts/gen_certs.sh` on the server (add `IP:<that ip>` if needed), then restart the server. |
| Two PCs keep going online/offline in turn, or the dashboard shows one PC that flickers | The same zip was copied to several PCs. Make one zip per PC with a different name (section 8). |
| Everything worked yesterday, today agents can't connect | Your server's IP probably changed. See "If your server's IP address changes" in section 8. |
| `package_windows.sh` says enrollment failed | That PC name is already used. Choose another name: a name can only be used once, even after revoking it. |
