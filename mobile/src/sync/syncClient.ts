import type {
  DeviceStatusV1,
  TelemetrySample,
  TripAckRequest,
  TripAckResponse,
  TripSamplesPage,
  TripSummary,
} from "../types/telemetry";

export interface LocalTripStore {
  getLastSequence(tripId: string): Promise<number>;
  saveSamples(tripId: string, samples: TelemetrySample[]): Promise<void>;
  markTripSynced(tripId: string, lastSequence: number, sampleCount: number): Promise<void>;
}

export interface SyncProgress {
  tripId: string;
  downloadedSamples: number;
  lastSequence: number;
  completed: boolean;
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
   * únicamente después de persistir todas las muestras.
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
      if (page.samples.length > 0) {
        await store.saveSamples(trip.trip_id, page.samples);
        totalSaved += page.samples.length;
        cursor = page.next_sequence;
      }
      hasMore = page.has_more && page.samples.length > 0;
      onProgress?.({
        tripId: trip.trip_id,
        downloadedSamples: totalSaved,
        lastSequence: cursor,
        completed: !hasMore,
      });
    }

    const ack = await this.acknowledgeTrip({
      trip_id: trip.trip_id,
      last_sequence: cursor,
      sample_count: trip.sample_count,
    });

    if (ack.accepted) {
      await store.markTripSynced(trip.trip_id, cursor, trip.sample_count);
    }
    return ack;
  }
}
