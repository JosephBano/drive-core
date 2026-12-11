-- Migración 2: sesión del viaje y muestras telemetry-v3 con parámetros por identificador.

ALTER TABLE trips ADD COLUMN firmware TEXT;
-- Dato personal: no sale del teléfono.
ALTER TABLE trips ADD COLUMN vin TEXT;
ALTER TABLE trips ADD COLUMN protocol TEXT;
ALTER TABLE trips ADD COLUMN profile_id TEXT;
ALTER TABLE trips ADD COLUMN profile_version INTEGER;
ALTER TABLE trips ADD COLUMN catalog_version INTEGER;
-- Lista JSON. NULL si se desconocen, '[]' si el vehículo no tiene.
ALTER TABLE trips ADD COLUMN supported_pids TEXT;

-- SQLite no permite quitar NOT NULL a una columna: hay que rehacer la tabla. Los campos fijos
-- son obligatorios solo en v1 y v2; una muestra v3 guarda sus valores en telemetry_values.
CREATE TABLE telemetry_samples_new (
  trip_id TEXT NOT NULL,
  sequence INTEGER NOT NULL,
  version INTEGER NOT NULL,
  source TEXT,
  rpm REAL,
  speed_kmh INTEGER,
  coolant_c INTEGER,
  battery_v REAL,
  uptime_ms INTEGER,
  gnss_valid INTEGER NOT NULL DEFAULT 0,
  gnss_lat REAL,
  gnss_lon REAL,
  gnss_speed_kmh REAL,
  PRIMARY KEY (trip_id, sequence),
  FOREIGN KEY (trip_id) REFERENCES trips(trip_id) ON DELETE CASCADE,
  CHECK (CASE WHEN version < 3
    THEN source IS NOT NULL AND rpm IS NOT NULL AND speed_kmh IS NOT NULL AND coolant_c IS NOT NULL
    ELSE uptime_ms IS NOT NULL
  END)
);

INSERT INTO telemetry_samples_new (
  trip_id, sequence, version, source, rpm, speed_kmh, coolant_c, battery_v,
  gnss_valid, gnss_lat, gnss_lon, gnss_speed_kmh
)
SELECT
  trip_id, sequence, version, source, rpm, speed_kmh, coolant_c, battery_v,
  gnss_valid, gnss_lat, gnss_lon, gnss_speed_kmh
FROM telemetry_samples;

-- Con la tabla se va idx_samples_trip_seq, que repetía el índice de la clave primaria.
DROP TABLE telemetry_samples;
ALTER TABLE telemetry_samples_new RENAME TO telemetry_samples;

CREATE TABLE telemetry_values (
  trip_id TEXT NOT NULL,
  sequence INTEGER NOT NULL,
  param_id TEXT NOT NULL,
  value REAL NOT NULL,
  src TEXT NOT NULL,
  PRIMARY KEY (trip_id, sequence, param_id),
  FOREIGN KEY (trip_id) REFERENCES trips(trip_id) ON DELETE CASCADE
);
