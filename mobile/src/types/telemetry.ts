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
  /** Voltaje en el conector (ATRV); ausente si el adaptador no lo informa. */
  battery_v?: number;
  gnss: GnssFix;
  dtcs: string[];
}

export type TelemetrySample = TelemetrySampleV1 | TelemetrySampleV2;

/** Protocolo OBD detectado (contracts/sync-status-v1.schema.json). */
export type ObdProtocolId =
  | "sae-j1850-pwm"
  | "sae-j1850-vpw"
  | "iso9141-2"
  | "iso14230-4-kwp-5baud"
  | "iso14230-4-kwp-fast"
  | "iso15765-4-can-11-500"
  | "iso15765-4-can-29-500"
  | "iso15765-4-can-11-250"
  | "iso15765-4-can-29-250"
  | "sae-j1939"
  | "user1-can"
  | "user2-can";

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
  /** VIN (ISO 3779); ausente si el vehículo no lo informa. Dato personal: no sale del teléfono. */
  vin?: string;
  /** Ausente hasta que el adaptador detecta el protocolo. */
  protocol?: ObdProtocolId;
  /** PIDs del servicio 01 que implementa el vehículo, en hexadecimal; ausente si no los informó. */
  supported_pids?: string[];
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
