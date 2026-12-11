import type {
  DeviceStatusV1,
  TelemetrySample,
  TripAckRequest,
  TripAckResponse,
  TripSamplesPage,
  TripSessionV1,
  TripSummary,
} from "../types/telemetry";

export interface LocalTripStore {
  getLastSequence(tripId: string): Promise<number>;
  getSampleCount(tripId: string): Promise<number>;
  /** Se puede recibir la misma sesión varias veces. */
  saveSession(session: TripSessionV1): Promise<void>;
  /** Idempotente por `(trip_id, sequence)`. */
  saveSamples(tripId: string, samples: TelemetrySample[]): Promise<void>;
  markTripSynced(tripId: string, lastSequence: number, sampleCount: number): Promise<void>;
}

export interface SyncProgress {
  tripId: string;
  downloadedSamples: number;
  lastSequence: number;
  completed: boolean;
}

/** Contratos que entiende esta app: session-v1 y telemetry-v1, v2 y v3. */
function isSupported({ type, version }: { type?: unknown; version?: unknown }): boolean {
  switch (type) {
    case "session":
      return version === 1;
    case "sample":
      return version === 3;
    case undefined:
      return version === 1 || version === 2;
    default:
      return false;
  }
}

/**
 * Separa la sesión de las muestras de una página. Lanza si no cumple contracts/sync-protocol-v1.md:
 * seguir con ella podría confirmar un viaje incompleto o pedir la misma página sin fin.
 */
function readPage(
  tripId: string,
  cursor: number,
  page: TripSamplesPage
): { session: TripSessionV1 | undefined; samples: TelemetrySample[] } {
  if (page.trip_id !== tripId) {
    throw new Error(`Wrong trip: requested ${tripId}, received ${page.trip_id}`);
  }

  let session: TripSessionV1 | undefined;
  const samples: TelemetrySample[] = [];
  for (const record of page.samples) {
    if (!isSupported(record)) {
      throw new Error(`Unsupported record in trip ${tripId}: ${record.type ?? "sample"} v${record.version}`);
    }
    if (record.type !== "session") {
      samples.push(record);
    } else if (record.trip_id === tripId) {
      session = record;
    } else {
      throw new Error(`Wrong trip: requested ${tripId}, received the session of ${record.trip_id}`);
    }
  }

  const last = samples.at(-1)?.sequence;
  const valid = last === undefined ? !page.has_more : last > cursor && page.next_sequence === last;
  if (!valid) {
    throw new Error(
      `Invalid page in trip ${tripId} after sequence ${cursor}: ` +
        `last sample ${last}, next_sequence ${page.next_sequence}`
    );
  }
  if (cursor === -1 && !session && samples[0]?.version === 3) {
    throw new Error(`Missing session in trip ${tripId}`);
  }
  return { session, samples };
}

export class DriveCoreSyncClient {
  private readonly baseUrl: string;
  private readonly fetchImpl: typeof fetch;

  constructor(baseUrl: string = "http://192.168.4.1", fetchImpl: typeof fetch = fetch) {
    this.baseUrl = baseUrl;
    this.fetchImpl = fetchImpl;
  }

  async getStatus(): Promise<DeviceStatusV1> {
    const res = await this.fetchImpl(`${this.baseUrl}/api/v1/status`);
    if (!res.ok) {
      throw new Error(`Status HTTP ${res.status}`);
    }
    return (await res.json()) as DeviceStatusV1;
  }

  async listTrips(): Promise<TripSummary[]> {
    const res = await this.fetchImpl(`${this.baseUrl}/api/v1/trips`);
    if (!res.ok) {
      throw new Error(`Trips HTTP ${res.status}`);
    }
    const body = (await res.json()) as { trips: TripSummary[] };
    return body.trips;
  }

  async fetchSamplesPage(
    tripId: string,
    afterSequence: number,
    limit = 100
  ): Promise<TripSamplesPage> {
    const url =
      `${this.baseUrl}/api/v1/trips/${encodeURIComponent(tripId)}/samples` +
      `?after_sequence=${afterSequence}&limit=${limit}`;
    const res = await this.fetchImpl(url);
    if (!res.ok) {
      throw new Error(`Samples HTTP ${res.status}`);
    }
    return (await res.json()) as TripSamplesPage;
  }

  async acknowledgeTrip(ack: TripAckRequest): Promise<TripAckResponse> {
    const url = `${this.baseUrl}/api/v1/trips/${encodeURIComponent(ack.trip_id)}/ack`;
    const res = await this.fetchImpl(url, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(ack),
    });
    if (!res.ok) {
      throw new Error(`ACK HTTP ${res.status}`);
    }
    return (await res.json()) as TripAckResponse;
  }

  /**
   * Descarga reanudable de un viaje completo hacia SQLite local y envía ACK
   * únicamente después de persistir todas las muestras anunciadas.
   */
  async syncTrip(
    trip: TripSummary,
    store: LocalTripStore,
    onProgress?: (progress: SyncProgress) => void
  ): Promise<TripAckResponse> {
    let cursor = await store.getLastSequence(trip.trip_id);
    let totalSaved = 0;
    let hasMore = true;

    while (hasMore) {
      const page = await this.fetchSamplesPage(trip.trip_id, cursor, 100);
      const { session, samples } = readPage(trip.trip_id, cursor, page);
      // Antes que las muestras: al reanudar, la página con la sesión ya no se vuelve a pedir.
      if (session) {
        await store.saveSession(session);
      }
      if (samples.length > 0) {
        await store.saveSamples(trip.trip_id, samples);
        totalSaved += samples.length;
        cursor = page.next_sequence;
      }
      hasMore = page.has_more;
      onProgress?.({
        tripId: trip.trip_id,
        downloadedSamples: totalSaved,
        lastSequence: cursor,
        completed: !hasMore,
      });
    }

    // Puede haber más que las anunciadas, si el viaje creció desde que se listó.
    const stored = await store.getSampleCount(trip.trip_id);
    if (stored === 0 || stored < trip.sample_count) {
      throw new Error(`Trip ${trip.trip_id} incomplete: stored ${stored} of ${trip.sample_count} samples`);
    }
    const ack = await this.acknowledgeTrip({
      trip_id: trip.trip_id,
      last_sequence: cursor,
      sample_count: stored,
    });

    if (ack.accepted) {
      await store.markTripSynced(trip.trip_id, cursor, stored);
    }
    return ack;
  }
}
