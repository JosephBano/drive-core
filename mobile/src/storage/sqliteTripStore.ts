import type { LocalTripStore } from "../sync/syncClient";
import type {
  GnssFix,
  GnssFixV3,
  ParamSource,
  TelemetrySample,
  TelemetrySampleV3,
  TelemetrySource,
  TripSessionV1,
} from "../types/telemetry";
import type { SqlDatabase, SqlValue } from "./database";

interface SampleRow {
  sequence: number;
  version: TelemetrySample["version"];
  source: TelemetrySource | null;
  rpm: number | null;
  speed_kmh: number | null;
  coolant_c: number | null;
  battery_v: number | null;
  uptime_ms: number | null;
  gnss_valid: number;
  gnss_lat: number | null;
  gnss_lon: number | null;
  gnss_speed_kmh: number | null;
}

/** Viajes en SQLite. La base debe estar migrada (`migrate`). */
export class SqliteTripStore implements LocalTripStore {
  private readonly db: SqlDatabase;
  private readonly deviceId: string;

  /** `deviceId` es el `device_id` de `GET /status`: los viajes v1 y v2 no lo informan. */
  constructor(db: SqlDatabase, deviceId: string) {
    this.db = db;
    this.deviceId = deviceId;
  }

  async getLastSequence(tripId: string): Promise<number> {
    const [row] = await this.db.getAllAsync<{ last: number | null }>(
      "SELECT MAX(sequence) AS last FROM telemetry_samples WHERE trip_id = ?",
      [tripId]
    );
    return row?.last ?? -1;
  }

  async getSampleCount(tripId: string): Promise<number> {
    const [row] = await this.db.getAllAsync<{ total: number }>(
      "SELECT COUNT(*) AS total FROM telemetry_samples WHERE trip_id = ?",
      [tripId]
    );
    return row?.total ?? 0;
  }

  async saveSession(session: TripSessionV1): Promise<void> {
    const { vin, protocol, profile } = session.vehicle;
    await this.db.runAsync(
      `INSERT INTO trips (trip_id, device_id, firmware, vin, protocol, profile_id, profile_version,
         catalog_version, supported_pids)
       VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
       ON CONFLICT (trip_id) DO UPDATE SET
         device_id = excluded.device_id,
         firmware = excluded.firmware,
         vin = excluded.vin,
         protocol = excluded.protocol,
         profile_id = excluded.profile_id,
         profile_version = excluded.profile_version,
         catalog_version = excluded.catalog_version,
         supported_pids = excluded.supported_pids`,
      [
        session.trip_id,
        session.device_id,
        session.firmware,
        vin ?? null,
        protocol ?? null,
        profile?.id ?? null,
        profile?.version ?? null,
        session.catalog_version,
        session.supported_pids ? JSON.stringify(session.supported_pids) : null,
      ]
    );
  }

  /** Guarda todas las muestras o ninguna. Las que ya estaban conservan su contenido. */
  async saveSamples(tripId: string, samples: TelemetrySample[]): Promise<void> {
    await this.db.withTransactionAsync(async () => {
      await this.db.runAsync(
        "INSERT INTO trips (trip_id, device_id) VALUES (?, ?) ON CONFLICT (trip_id) DO NOTHING",
        [tripId, this.deviceId]
      );
      for (const sample of samples) {
        await this.saveSample(tripId, sample);
      }
    });
  }

  private async saveSample(tripId: string, sample: TelemetrySample): Promise<void> {
    const fixed = sample.version === 3 ? undefined : sample;
    const gnss: GnssFix | undefined = sample.version === 1 ? undefined : sample.gnss;
    const row: SqlValue[] = [
      tripId,
      sample.sequence,
      sample.version,
      fixed?.source ?? null,
      fixed?.rpm ?? null,
      fixed?.speed_kmh ?? null,
      fixed?.coolant_c ?? null,
      sample.version === 2 ? (sample.battery_v ?? null) : null,
      sample.version === 3 ? sample.uptime_ms : null,
      gnss?.valid ? 1 : 0,
      gnss?.lat ?? null,
      gnss?.lon ?? null,
      gnss?.speed_kmh ?? null,
    ];
    const { changes } = await this.db.runAsync(
      `INSERT INTO telemetry_samples (trip_id, sequence, version, source, rpm, speed_kmh, coolant_c,
         battery_v, uptime_ms, gnss_valid, gnss_lat, gnss_lon, gnss_speed_kmh)
       VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
       ON CONFLICT (trip_id, sequence) DO NOTHING`,
      row
    );
    if (changes === 0 || sample.version === 1) {
      return;
    }

    if (sample.version === 3) {
      for (const [paramId, { v, src }] of Object.entries(sample.params)) {
        await this.db.runAsync(
          "INSERT INTO telemetry_values (trip_id, sequence, param_id, value, src) VALUES (?, ?, ?, ?, ?)",
          [tripId, sample.sequence, paramId, v, src]
        );
      }
    }
    for (const code of sample.dtcs) {
      await this.db.runAsync(
        `INSERT INTO dtc_events (trip_id, sequence, code) VALUES (?, ?, ?)
         ON CONFLICT (trip_id, sequence, code) DO NOTHING`,
        [tripId, sample.sequence, code]
      );
    }
  }

  async markTripSynced(tripId: string, lastSequence: number, sampleCount: number): Promise<void> {
    await this.db.runAsync(
      "UPDATE trips SET synced = 1, last_synced_sequence = ?, sample_count = ? WHERE trip_id = ?",
      [lastSequence, sampleCount, tripId]
    );
  }

  /** Muestras del viaje en orden, cada una con la versión del contrato en que llegó. */
  async getSamples(tripId: string): Promise<TelemetrySample[]> {
    const rows = await this.db.getAllAsync<SampleRow>(
      "SELECT * FROM telemetry_samples WHERE trip_id = ? ORDER BY sequence",
      [tripId]
    );
    const values = await this.db.getAllAsync<{
      sequence: number;
      param_id: string;
      value: number;
      src: ParamSource;
    }>("SELECT sequence, param_id, value, src FROM telemetry_values WHERE trip_id = ?", [tripId]);
    const events = await this.db.getAllAsync<{ sequence: number; code: string }>(
      "SELECT sequence, code FROM dtc_events WHERE trip_id = ? ORDER BY id",
      [tripId]
    );

    const params = new Map<number, TelemetrySampleV3["params"]>();
    for (const { sequence, param_id, value, src } of values) {
      const sampleParams = params.get(sequence) ?? {};
      sampleParams[param_id] = { v: value, src };
      params.set(sequence, sampleParams);
    }
    const dtcs = new Map<number, string[]>();
    for (const { sequence, code } of events) {
      const codes = dtcs.get(sequence) ?? [];
      codes.push(code);
      dtcs.set(sequence, codes);
    }

    return rows.map((row) => toSample(row, params.get(row.sequence) ?? {}, dtcs.get(row.sequence) ?? []));
  }
}

// El CHECK de la tabla garantiza los campos obligatorios de cada versión.
function toSample(row: SampleRow, params: TelemetrySampleV3["params"], dtcs: string[]): TelemetrySample {
  const { sequence } = row;
  if (row.version === 3) {
    const gnss = toGnss(row) as GnssFixV3;
    return { type: "sample", version: 3, sequence, uptime_ms: row.uptime_ms!, params, gnss, dtcs };
  }
  const fixed = { sequence, rpm: row.rpm!, speed_kmh: row.speed_kmh!, coolant_c: row.coolant_c! };
  if (row.version === 1) {
    return { version: 1, source: "simulated", ...fixed };
  }
  return {
    version: 2,
    source: row.source!,
    ...fixed,
    ...(row.battery_v !== null && { battery_v: row.battery_v }),
    gnss: toGnss(row),
    dtcs,
  };
}

function toGnss(row: SampleRow): GnssFix {
  return {
    valid: row.gnss_valid === 1,
    ...(row.gnss_lat !== null && { lat: row.gnss_lat }),
    ...(row.gnss_lon !== null && { lon: row.gnss_lon }),
    ...(row.gnss_speed_kmh !== null && { speed_kmh: row.gnss_speed_kmh }),
  };
}
