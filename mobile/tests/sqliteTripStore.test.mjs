import assert from "node:assert/strict";
import { test } from "node:test";

import { migrate } from "../src/storage/migrate.ts";
import { SqliteTripStore } from "../src/storage/sqliteTripStore.ts";
import { count, fixture, migrations, openDatabase } from "./support.mjs";

const v1 = { version: 1, source: "simulated", sequence: 0, rpm: 800, speed_kmh: 0, coolant_c: 70 };
const v2 = {
  version: 2, source: "obd2", sequence: 1, rpm: 2600, speed_kmh: 48, coolant_c: 85, battery_v: 14.1,
  gnss: { valid: true, lat: 4.71, lon: -74.07, speed_kmh: 47.5 }, dtcs: ["P0133"],
};
const v3 = {
  type: "sample", version: 3, sequence: 2, uptime_ms: 3000,
  params: { "engine.rpm": { v: 812.25, src: "j1979" }, "vehicle.battery_voltage": { v: 13.8, src: "adapter" } },
  gnss: { valid: true, lat: 4.711, lon: -74.0721 }, dtcs: ["P0118", "P0133"],
};

async function openStore() {
  const db = openDatabase();
  await migrate(db, migrations);
  return { db, store: new SqliteTripStore(db, "drivecore-test") };
}

for (const name of ["aveo", "can", "racer"]) {
  test(`stores the v3 ${name} trip without losing samples`, async () => {
    const { store } = await openStore();
    const [session, ...samples] = fixture(`telemetry-v3/${name}.jsonl`);

    await store.saveSession(session);
    await store.saveSamples(session.trip_id, samples);

    assert.deepEqual(await store.getSamples(session.trip_id), samples);
    assert.equal(await store.getLastSequence(session.trip_id), 1);
  });
}

test("keeps v1, v2 and v3 samples of the same trip in order", async () => {
  const { store } = await openStore();
  await store.saveSamples("trip", [v1, v2, v3]);
  assert.deepEqual(await store.getSamples("trip"), [v1, v2, v3]);
});

test("a sample received twice is stored once and keeps its first content", async () => {
  const { db, store } = await openStore();
  await store.saveSamples("trip", [v2, v3]);
  // Mismas secuencias con otro contenido: ni parámetros ni códigos se mezclan.
  await store.saveSamples("trip", [
    { ...v3, sequence: 1 },
    { ...v3, params: { "vehicle.speed": { v: 9, src: "sim" } }, dtcs: ["U0100"] },
  ]);

  assert.deepEqual(await store.getSamples("trip"), [v2, v3]);
  assert.equal(await count(db, "telemetry_values"), 2);
  assert.equal(await count(db, "dtc_events"), 3);
});

test("a page with an invalid sample is not stored at all", async () => {
  const { store } = await openStore();
  const invalid = { ...v3, sequence: 3, params: { "engine.rpm": { v: null, src: "j1979" } } };

  await assert.rejects(store.saveSamples("trip", [v3, invalid]), /NOT NULL/);
  assert.equal(await store.getLastSequence("trip"), -1);
});

test("the same sequence in two trips does not collide", async () => {
  const { store } = await openStore();
  await store.saveSamples("trip-a", [v3]);
  await store.saveSamples("trip-b", [{ ...v3, params: {} }]);

  assert.equal(await store.getSampleCount("trip-a"), 1);
  assert.equal(await store.getSampleCount("trip-c"), 0);
  assert.deepEqual(await store.getSamples("trip-a"), [v3]);
  assert.deepEqual(await store.getSamples("trip-b"), [{ ...v3, params: {} }]);
});

test("saves the session fields on the trip", async () => {
  const { db, store } = await openStore();
  const [session] = fixture("telemetry-v3/can.jsonl");
  await store.saveSession(session);

  const [trip] = await db.getAllAsync("SELECT * FROM trips", []);
  assert.equal(trip.device_id, "drivecore-test");
  assert.equal(trip.vin, "TEST0000000000001");
  assert.equal(trip.protocol, "iso15765-4-can-11-500");
  assert.equal(trip.profile_id, "test/can");
  assert.equal(trip.profile_version, 1);
  assert.equal(trip.firmware, "0.4.0");
  assert.equal(trip.catalog_version, 1);
  assert.equal(trip.supported_pids, '["01:0D","01:0C"]');
});

test("tells unknown supported PIDs from none", async () => {
  const { db, store } = await openStore();
  const [racer] = fixture("telemetry-v3/racer.jsonl");
  const { supported_pids: _, ...unknown } = racer;
  await store.saveSession(racer);
  await store.saveSession({ ...unknown, trip_id: "trip-unknown" });

  const trips = await db.getAllAsync("SELECT trip_id, vin, protocol, supported_pids FROM trips ORDER BY trip_id", []);
  assert.deepEqual(trips, [
    { trip_id: "trip-racer", vin: null, protocol: null, supported_pids: "[]" },
    { trip_id: "trip-unknown", vin: null, protocol: null, supported_pids: null },
  ]);
});

test("receiving the session again keeps the samples already stored", async () => {
  const { db, store } = await openStore();
  const [session, ...samples] = fixture("telemetry-v3/aveo.jsonl");
  await store.saveSession(session);
  await store.saveSamples(session.trip_id, samples);
  await store.saveSession(session);

  assert.equal(await count(db, "trips"), 1);
  assert.deepEqual(await store.getSamples(session.trip_id), samples);
});

test("marks a trip synced", async () => {
  const { db, store } = await openStore();
  await store.saveSamples("trip", [v1, v2, v3]);
  await store.markTripSynced("trip", 2, 3);

  const [trip] = await db.getAllAsync("SELECT synced, last_synced_sequence, sample_count FROM trips", []);
  assert.deepEqual(trip, { synced: 1, last_synced_sequence: 2, sample_count: 3 });
});
