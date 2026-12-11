-- Migración 1: esquema inicial de DriveCore Mobile (offline-first, idempotente).

CREATE TABLE IF NOT EXISTS trips (
  trip_id TEXT PRIMARY KEY,
  device_id TEXT NOT NULL,
  started_at TEXT,
  sample_count INTEGER NOT NULL DEFAULT 0,
  last_synced_sequence INTEGER NOT NULL DEFAULT -1,
  synced INTEGER NOT NULL DEFAULT 0,
  created_at TEXT NOT NULL DEFAULT (datetime('now'))
);

CREATE TABLE IF NOT EXISTS telemetry_samples (
  trip_id TEXT NOT NULL,
  sequence INTEGER NOT NULL,
  version INTEGER NOT NULL,
  source TEXT NOT NULL,
  rpm REAL NOT NULL,
  speed_kmh INTEGER NOT NULL,
  coolant_c INTEGER NOT NULL,
  battery_v REAL,
  gnss_valid INTEGER NOT NULL DEFAULT 0,
  gnss_lat REAL,
  gnss_lon REAL,
  gnss_speed_kmh REAL,
  PRIMARY KEY (trip_id, sequence),
  FOREIGN KEY (trip_id) REFERENCES trips(trip_id) ON DELETE CASCADE
);

CREATE TABLE IF NOT EXISTS dtc_events (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  trip_id TEXT NOT NULL,
  sequence INTEGER NOT NULL,
  code TEXT NOT NULL,
  detected_at TEXT NOT NULL DEFAULT (datetime('now')),
  UNIQUE (trip_id, sequence, code),
  FOREIGN KEY (trip_id) REFERENCES trips(trip_id) ON DELETE CASCADE
);

CREATE INDEX IF NOT EXISTS idx_samples_trip_seq
  ON telemetry_samples (trip_id, sequence);

CREATE INDEX IF NOT EXISTS idx_dtc_events_code
  ON dtc_events (code);
