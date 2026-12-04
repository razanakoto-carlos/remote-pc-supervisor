-- Schéma SQLite du serveur de supervision.
-- Chargé au démarrage par le serveur (idempotent : IF NOT EXISTS).

PRAGMA foreign_keys = ON;

-- Comptes des administrateurs de l'interface web.
-- role : observateur (lecture) < technicien (diagnostic + assistance) < admin (gestion)
CREATE TABLE IF NOT EXISTS admins (
  id            INTEGER PRIMARY KEY,
  login         TEXT NOT NULL UNIQUE,
  pwd_hash      TEXT NOT NULL,                 -- pbkdf2_sha256$iter$sel$hash
  role          TEXT NOT NULL CHECK (role IN ('observateur', 'technicien', 'admin')),
  active        INTEGER NOT NULL DEFAULT 1,
  failed_logins INTEGER NOT NULL DEFAULT 0,
  locked_until  INTEGER NOT NULL DEFAULT 0,    -- epoch (s)
  created_at    INTEGER NOT NULL,
  last_login    INTEGER
);

-- Postes (agents) autorisés à se connecter.
CREATE TABLE IF NOT EXISTS agents (
  id          TEXT PRIMARY KEY,                -- identifiant choisi à l'enrôlement
  token_hash  TEXT NOT NULL,                   -- SHA-256 du jeton secret de l'agent
  hostname    TEXT,
  os          TEXT,
  ip          TEXT,
  created_at  INTEGER NOT NULL,
  last_seen   INTEGER,
  revoked     INTEGER NOT NULL DEFAULT 0
);

-- Traçabilité des interventions (diagnostics et sessions d'assistance).
CREATE TABLE IF NOT EXISTS interventions (
  id              INTEGER PRIMARY KEY,
  agent_id        TEXT NOT NULL,
  admin_login     TEXT NOT NULL,               -- texte : la trace survit au compte
  type            TEXT NOT NULL CHECK (type IN ('diagnostic', 'assistance')),
  reason          TEXT,                        -- motif saisi par l'administrateur
  status          TEXT NOT NULL CHECK (status IN ('en_attente', 'en_cours', 'terminee', 'refusee', 'echec')),
  requested_at    INTEGER NOT NULL,            -- demande
  started_at      INTEGER,                     -- début effectif (acceptation)
  ended_at        INTEGER,                     -- fin
  end_reason      TEXT,                        -- arret_utilisateur, arret_admin, perte_connexion...
  control_granted INTEGER NOT NULL DEFAULT 0,  -- contrôle souris/clavier accordé
  diagnostic      TEXT                         -- résultat du diagnostic (JSON)
);
CREATE INDEX IF NOT EXISTS idx_interv_agent ON interventions(agent_id, requested_at);
CREATE INDEX IF NOT EXISTS idx_interv_admin ON interventions(admin_login, requested_at);

-- Une intervention ne peut jamais être effacée.
CREATE TRIGGER IF NOT EXISTS interventions_no_delete
BEFORE DELETE ON interventions
BEGIN
  SELECT RAISE(ABORT, 'les interventions ne peuvent pas être supprimées');
END;

-- Journal d'audit en ajout seul (connexions, refus, gestion des comptes...).
CREATE TABLE IF NOT EXISTS audit_log (
  id      INTEGER PRIMARY KEY,
  ts      INTEGER NOT NULL,
  actor   TEXT NOT NULL,
  action  TEXT NOT NULL,
  target  TEXT,
  detail  TEXT
);

CREATE TRIGGER IF NOT EXISTS audit_no_update
BEFORE UPDATE ON audit_log
BEGIN
  SELECT RAISE(ABORT, 'le journal d''audit est en ajout seul');
END;

CREATE TRIGGER IF NOT EXISTS audit_no_delete
BEFORE DELETE ON audit_log
BEGIN
  SELECT RAISE(ABORT, 'le journal d''audit est en ajout seul');
END;
