export type TelemetrySource = "simulated" | "obd2";

export interface GnssFix {
  valid: boolean;
  lat?: number;
  lon?: number;
  speed_kmh?: number;
}

/** Sin fix solo se informa `valid`; con fix, la posición es obligatoria. */
export type GnssFixV3 =
  | { valid: false }
  | { valid: true; lat: number; lon: number; speed_kmh?: number };

export interface TelemetrySampleV1 {
  type?: undefined;
  version: 1;
  source: "simulated";
  sequence: number;
  rpm: number;
  speed_kmh: number;
  coolant_c: number;
}

export interface TelemetrySampleV2 {
  type?: undefined;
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

/** Origen de un valor. Sirve para depurar: se puede ignorar. */
export type ParamSource =
  | "sim"
  | "j1979"
  | "j1979-2"
  | "enhanced"
  | "adapter"
  | "can-broadcast"
  | "aldl";

export interface ParamValue {
  /** La unidad la fija el catálogo (`vehicle-db/`). */
  v: number;
  src: ParamSource;
}

export interface TelemetrySampleV3 {
  type: "sample";
  version: 3;
  sequence: number;
  /** Milisegundos desde el arranque del dispositivo. */
  uptime_ms: number;
  /** Por ID del catálogo (`engine.rpm`). Un parámetro que no se pudo leer no aparece. */
  params: Record<string, ParamValue>;
  gnss: GnssFixV3;
  dtcs: string[];
}

export type TelemetrySample = TelemetrySampleV1 | TelemetrySampleV2 | TelemetrySampleV3;

/** Registro de un viaje: `type` separa la sesión de las muestras y `version`, las muestras entre sí. */
export type TripRecord = TripSessionV1 | TelemetrySample;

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

/** Cabecera de un viaje v3 (contracts/session-v1.schema.json). */
export interface TripSessionV1 {
  type: "session";
  version: 1;
  trip_id: string;
  device_id: string;
  firmware: string;
  vehicle: {
    /** VIN (ISO 3779); ausente si el vehículo no lo informa. Dato personal: no sale del teléfono. */
    vin?: string;
    protocol?: ObdProtocolId;
    /** Perfil de `vehicle-db/`; `id` con la forma `marca/modelo-año`. */
    profile?: { id: string; version: number };
  };
  catalog_version: number;
  /** `SS:PP` o `22:DDDD` en hexadecimal; ausente si se desconocen, vacío si no hay ninguno. */
  supported_pids?: string[];
}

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
  /** En un viaje v3, la primera página empieza con la sesión. */
  samples: TripRecord[];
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
