export type TelemetrySource = "simulated" | "obd2";

export interface GnssFix {
  valid: boolean;
  lat?: number;
  lon?: number;
  speed_kmh?: number;
}

export interface TelemetrySampleV1 {
  version: 1;
  source: "simulated";
  sequence: number;
  rpm: number;
  speed_kmh: number;
  coolant_c: number;
}

export interface TelemetrySampleV2 {
  version: 2;
  source: TelemetrySource;
  sequence: number;
  rpm: number;
  speed_kmh: number;
  coolant_c: number;
  gnss: GnssFix;
  dtcs: string[];
}

export type TelemetrySample = TelemetrySampleV1 | TelemetrySampleV2;

export interface DeviceStatusV1 {
  protocol_version: 1;
  device_id: string;
  firmware_version: string;
  sd_ok: boolean;
  obd_reading: boolean;
  gnss_fix: boolean;
  audio_muted: boolean;
  pending_trips: number;
  active_dtcs: string[];
}

export interface TripSummary {
  trip_id: string;
  sample_count: number;
  synced: boolean;
  active_dtcs: string[];
}

export interface TripSamplesPage {
  trip_id: string;
  next_sequence: number;
  has_more: boolean;
  samples: TelemetrySample[];
}

export interface TripAckRequest {
  trip_id: string;
  last_sequence: number;
  sample_count: number;
}

export interface TripAckResponse {
  accepted: boolean;
  trip_id: string;
  synced: boolean;
}
