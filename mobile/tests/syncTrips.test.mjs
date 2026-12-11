import assert from "node:assert/strict";
import { test } from "node:test";

import { migrate } from "../src/storage/migrate.ts";
import { SqliteTripStore } from "../src/storage/sqliteTripStore.ts";
import { DriveCoreSyncClient } from "../src/sync/syncClient.ts";
import { count, fixture, migrations, openDatabase } from "./support.mjs";

const v1 = { version: 1, source: "simulated", sequence: 0, rpm: 800, speed_kmh: 0, coolant_c: 70 };
const [, v2] = fixture("telemetry-v2.jsonl");
const v3 = {
  type: "sample", version: 3, sequence: 2, uptime_ms: 3000,
  params: { "engine.rpm": { v: 812.25, src: "j1979" } }, gnss: { valid: false }, dtcs: ["P0118"],
};

async function openStore() {
  const db = openDatabase();
  await migrate(db, migrations);
  return { db, store: new SqliteTripStore(db, "drivecore-test") };
}

function tripOf(tripId, sampleCount) {
  return { trip_id: tripId, sample_count: sampleCount, synced: false, active_dtcs: [] };
}

/**
 * Dispositivo que reparte los registros en páginas de `size` muestras. La sesión abre la primera
 * página y no cuenta. `acks` acumula las confirmaciones; `failAt` corta esa petición de muestras.
 */
function device(tripId, records, { size = 100, failAt } = {}) {
  const session = records.filter(({ type }) => type === "session");
  const samples = records.filter(({ type }) => type !== "session");
  const acks = [];
  let requests = 0;
  const client = new DriveCoreSyncClient("http://drivecore.test", async (url, options) => {
    if (url.endsWith("/ack")) {
      acks.push(JSON.parse(options.body));
      return Response.json({ accepted: true, trip_id: tripId, synced: true });
    }
    if (++requests === failAt) return new Response(null, { status: 503 });
    const after = Number(new URL(url).searchParams.get("after_sequence"));
    const pending = samples.filter(({ sequence }) => sequence > after);
    const page = pending.slice(0, size);
    return Response.json({
      trip_id: tripId,
      next_sequence: page.at(-1)?.sequence ?? after,
      has_more: pending.length > size,
      samples: after === -1 ? [...session, ...page] : page,
    });
  });
  return { client, acks };
}

for (const name of ["aveo", "can", "racer"]) {
  test(`syncs the v3 ${name} trip with its session`, async () => {
    const { db, store } = await openStore();
    const records = fixture(`telemetry-v3/${name}.jsonl`);
    const [session, ...samples] = records;
    const { client, acks } = device(session.trip_id, records);
    const progress = [];

    await client.syncTrip(tripOf(session.trip_id, 2), store, (value) => progress.push(value));

    assert.deepEqual(await store.getSamples(session.trip_id), samples);
    const [trip] = await db.getAllAsync("SELECT firmware, synced FROM trips", []);
    assert.deepEqual(trip, { firmware: session.firmware, synced: 1 });
    assert.deepEqual(acks, [{ trip_id: session.trip_id, last_sequence: 1, sample_count: 2 }]);
    assert.equal(progress.at(-1).downloadedSamples, 2);
  });
}

test("resumes a trip that mixes v1, v2 and v3 without duplicating samples", async () => {
  const { db, store } = await openStore();
  const samples = [v1, v2, v3];
  const interrupted = device("trip", samples, { size: 2, failAt: 2 });
  await assert.rejects(interrupted.client.syncTrip(tripOf("trip", 3), store), /Samples HTTP 503/);
  assert.deepEqual(interrupted.acks, []);
  assert.equal(await store.getLastSequence("trip"), 1);

  const { client, acks } = device("trip", samples, { size: 2 });
  await client.syncTrip(tripOf("trip", 3), store);
  // Un viaje ya sincronizado se puede volver a pedir.
  await client.syncTrip(tripOf("trip", 3), store);

  assert.deepEqual(await store.getSamples("trip"), samples);
  assert.equal(await count(db, "telemetry_samples"), 3);
  assert.equal(await count(db, "telemetry_values"), 1);
  assert.deepEqual(acks[0], { trip_id: "trip", last_sequence: 2, sample_count: 3 });
});

for (const [name, record] of Object.entries({
  "a newer sample": { ...v3, version: 4 },
  "a newer session": { ...fixture("telemetry-v3/can.jsonl")[0], version: 2 },
  "an unknown type": { type: "event", version: 1, sequence: 2 },
  "a v3 sample without its type": { ...v3, type: undefined },
})) {
  test(`does not acknowledge a trip with ${name}`, async () => {
    const { store } = await openStore();
    const { client, acks } = device("trip-can", [v1, v2, record]);

    await assert.rejects(client.syncTrip(tripOf("trip-can", 3), store), /Unsupported record/);
    assert.deepEqual(acks, []);
    assert.equal(await store.getLastSequence("trip-can"), -1);
  });
}

test("does not acknowledge a trip whose session belongs to another one", async () => {
  const { db, store } = await openStore();
  const { client, acks } = device("trip", fixture("telemetry-v3/can.jsonl"));

  await assert.rejects(client.syncTrip(tripOf("trip", 2), store), /trip-can/);
  assert.deepEqual(acks, []);
  assert.equal(await count(db, "trips"), 0);
});

const [canSession, canFirst, canLast] = fixture("telemetry-v3/can.jsonl");

/** Dispositivo que responde siempre la misma página, válida salvo por lo que cambie `page`. */
async function syncPage(page, sampleCount = 2) {
  const { db, store } = await openStore();
  const acks = [];
  let requests = 0;
  const client = new DriveCoreSyncClient("http://drivecore.test", async (url, options) => {
    if (url.endsWith("/ack")) {
      acks.push(JSON.parse(options.body));
      return Response.json({ accepted: true, trip_id: "trip-can", synced: true });
    }
    if (++requests > 3) throw new Error("endless loop");
    return Response.json({
      trip_id: "trip-can", next_sequence: 1, has_more: false, samples: [canSession, canFirst, canLast], ...page,
    });
  });
  return { db, acks, sync: client.syncTrip(tripOf("trip-can", sampleCount), store) };
}

for (const [name, page] of Object.entries({
  "announces more samples but sends none": { has_more: true, samples: [] },
  "announces more samples but sends only the session": { has_more: true, samples: [canSession] },
  "repeats the same page": { has_more: true },
  "sends more samples without next_sequence": { has_more: true, next_sequence: undefined },
  "sends the last page without next_sequence": { next_sequence: undefined },
  "skips samples": { has_more: true, next_sequence: 50 },
  "declares a next_sequence before the last sample": { next_sequence: 0 },
  "answers with another trip": { trip_id: "trip-other" },
  "sends a v3 trip without its session": { samples: [canFirst, canLast] },
})) {
  test(`does not acknowledge if the device ${name}`, async () => {
    const { acks, sync } = await syncPage(page);
    await assert.rejects(sync, /^Error: (Invalid page|Wrong trip|Missing session)/);
    assert.deepEqual(acks, []);
  });
}

test("stores nothing from an invalid page", async () => {
  const { db, sync } = await syncPage({ next_sequence: 50 });
  await assert.rejects(sync, /Invalid page/);
  assert.equal(await count(db, "trips"), 0);
  assert.equal(await count(db, "telemetry_samples"), 0);
});

test("does not acknowledge fewer samples than the device announced", async () => {
  const { db, acks, sync } = await syncPage({}, 10);
  await assert.rejects(sync, /2 of 10 samples/);
  assert.deepEqual(acks, []);
  const [trip] = await db.getAllAsync("SELECT synced FROM trips", []);
  assert.equal(trip.synced, 0);
});

test("does not acknowledge a trip without samples", async () => {
  const { acks, sync } = await syncPage({ next_sequence: -1, samples: [canSession] }, 0);
  await assert.rejects(sync, /0 of 0 samples/);
  assert.deepEqual(acks, []);
});

test("acknowledges the samples stored when the trip grew after being listed", async () => {
  const { db, acks, sync } = await syncPage({}, 1);
  await sync;
  assert.deepEqual(acks, [{ trip_id: "trip-can", last_sequence: 1, sample_count: 2 }]);
  const [trip] = await db.getAllAsync("SELECT sample_count FROM trips", []);
  assert.equal(trip.sample_count, 2);
});
