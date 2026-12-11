import assert from "node:assert/strict";
import { test } from "node:test";

import { DriveCoreSyncClient } from "../src/sync/syncClient.ts";

const baseUrl = "http://drivecore.test";
const trip = { trip_id: "trip/42", sample_count: 2, synced: false, active_dtcs: [] };
const tripPath = "/api/v1/trips/trip%2F42";
const ack = { accepted: true, trip_id: trip.trip_id, synced: true };

function page(sequence, hasMore) {
  return Response.json({
    trip_id: trip.trip_id,
    next_sequence: sequence,
    has_more: hasMore,
    samples: [{
      version: 1, source: "simulated", sequence, rpm: 800, speed_kmh: 0, coolant_c: 70,
    }],
  });
}

function memoryStore() {
  const sequences = [];
  const synced = [];
  return {
    sequences,
    synced,
    async getLastSequence(tripId) {
      assert.equal(tripId, trip.trip_id);
      return sequences.at(-1) ?? -1;
    },
    async getSampleCount() {
      return sequences.length;
    },
    async saveSamples(tripId, samples) {
      assert.equal(tripId, trip.trip_id);
      sequences.push(...samples.map((sample) => sample.sequence));
    },
    async markTripSynced(...args) {
      synced.push(args);
    },
  };
}

test("resumes after a failed page and acknowledges only after saving the last page", async () => {
  const store = memoryStore();
  const progress = [];
  const requests = [];
  let interrupted = false;
  const client = new DriveCoreSyncClient(baseUrl, async (url, options) => {
    const path = url.slice(baseUrl.length);
    requests.push(path);
    if (path === `${tripPath}/samples?after_sequence=-1&limit=100`) return page(0, true);
    if (path === `${tripPath}/samples?after_sequence=0&limit=100`) {
      if (!interrupted) {
        interrupted = true;
        return new Response(null, { status: 503 });
      }
      return page(1, false);
    }
    assert.equal(path, `${tripPath}/ack`);
    assert.deepEqual(store.sequences, [0, 1]);
    assert.deepEqual(store.synced, []);
    assert.equal(options.method, "POST");
    assert.equal(options.headers["Content-Type"], "application/json");
    assert.deepEqual(JSON.parse(options.body), {
      trip_id: trip.trip_id, last_sequence: 1, sample_count: 2,
    });
    return Response.json(ack);
  });

  await assert.rejects(client.syncTrip(trip, store, (value) => progress.push(value)), /Samples HTTP 503/);
  assert.deepEqual(store.sequences, [0]);
  assert.deepEqual(store.synced, []);

  assert.deepEqual(await client.syncTrip(trip, store, (value) => progress.push(value)), ack);
  assert.deepEqual(store.synced, [[trip.trip_id, 1, 2]]);
  assert.deepEqual(requests, [
    `${tripPath}/samples?after_sequence=-1&limit=100`,
    `${tripPath}/samples?after_sequence=0&limit=100`,
    `${tripPath}/samples?after_sequence=0&limit=100`,
    `${tripPath}/ack`,
  ]);
  assert.deepEqual(progress, [
    { tripId: trip.trip_id, downloadedSamples: 1, lastSequence: 0, completed: false },
    { tripId: trip.trip_id, downloadedSamples: 1, lastSequence: 1, completed: true },
  ]);
});

test("does not acknowledge if saving samples fails", async () => {
  const store = memoryStore();
  store.saveSamples = async () => { throw new Error("SQLite write failed"); };
  const client = new DriveCoreSyncClient(baseUrl, async (url) => {
    assert.equal(url, `${baseUrl}${tripPath}/samples?after_sequence=-1&limit=100`);
    return page(0, false);
  });

  await assert.rejects(client.syncTrip(trip, store), /SQLite write failed/);
  assert.deepEqual(store.synced, []);
});

test("keeps persisted samples without marking the trip synced on an ACK HTTP error", async () => {
  const store = memoryStore();
  const client = new DriveCoreSyncClient(baseUrl, async (url) =>
    url.endsWith("/ack") ? new Response(null, { status: 502 }) : page(0, false),
  );

  await assert.rejects(client.syncTrip({ ...trip, sample_count: 1 }, store), /ACK HTTP 502/);
  assert.deepEqual(store.sequences, [0]);
  assert.deepEqual(store.synced, []);
});

test("does not mark the trip synced if the server declines the ACK", async () => {
  const store = memoryStore();
  const rejected = { ...ack, accepted: false, synced: false };
  const client = new DriveCoreSyncClient(baseUrl, async (url) =>
    url.endsWith("/ack") ? Response.json(rejected) : page(0, false),
  );

  assert.deepEqual(await client.syncTrip({ ...trip, sample_count: 1 }, store), rejected);
  assert.deepEqual(store.synced, []);
});

test("reports HTTP errors from status and trip listing", async () => {
  const client = new DriveCoreSyncClient(baseUrl, async () => new Response(null, { status: 500 }));

  await assert.rejects(client.getStatus(), /Status HTTP 500/);
  await assert.rejects(client.listTrips(), /Trips HTTP 500/);
});
