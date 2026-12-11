import assert from "node:assert/strict";
import { test } from "node:test";

import { migrate } from "../src/storage/migrate.ts";
import { SqliteTripStore } from "../src/storage/sqliteTripStore.ts";
import { count, fixture, migrations, openDatabase } from "./support.mjs";

const [base] = migrations;

async function version(db) {
  return (await db.getAllAsync("PRAGMA user_version", []))[0].user_version;
}

/** Base creada antes de que hubiera migraciones: user_version 0 y un viaje v2 ya sincronizado. */
async function legacyDatabase() {
  const db = openDatabase();
  await db.execAsync(base);
  await db.execAsync(`
    INSERT INTO trips (trip_id, device_id, sample_count, last_synced_sequence, synced)
      VALUES ('trip-v2', 'esp32', 2, 1, 1);
    INSERT INTO telemetry_samples VALUES
      ('trip-v2', 0, 2, 'simulated', 800, 0, 70, NULL, 0, NULL, NULL, NULL),
      ('trip-v2', 1, 2, 'obd2', 2600, 48, 85, 14.1, 1, 4.71, -74.07, 47.5);
    INSERT INTO dtc_events (trip_id, sequence, code) VALUES ('trip-v2', 1, 'P0133');
  `);
  return db;
}

test("a v2 trip synced before the migration stays readable", async () => {
  const db = await legacyDatabase();
  await migrate(db, migrations);

  const store = new SqliteTripStore(db, "esp32");
  assert.deepEqual(await store.getSamples("trip-v2"), fixture("telemetry-v2.jsonl"));
  assert.equal(await store.getLastSequence("trip-v2"), 1);
  const [trip] = await db.getAllAsync("SELECT * FROM trips", []);
  assert.equal(trip.synced, 1);
  assert.equal(trip.sample_count, 2);
  assert.equal(trip.vin, null);
});

test("migrating again keeps the data and the version", async () => {
  const db = await legacyDatabase();
  await migrate(db, migrations);
  await migrate(db, migrations);

  assert.equal(await version(db), migrations.length);
  assert.equal(await count(db, "telemetry_samples"), 2);
});

test("a failed migration leaves the database at the previous version", async () => {
  const db = await legacyDatabase();
  const broken = [base, "ALTER TABLE trips ADD COLUMN half_done TEXT; SELECT * FROM missing_table;"];

  await assert.rejects(migrate(db, broken), /missing_table/);
  assert.equal(await version(db), 1);
  const columns = await db.getAllAsync("PRAGMA table_info(trips)", []);
  assert.ok(!columns.some(({ name }) => name === "half_done"));
  assert.equal(await count(db, "telemetry_samples"), 2);
});

test("refuses a database written by a newer app", async () => {
  const db = openDatabase();
  await db.execAsync(`PRAGMA user_version = ${migrations.length + 1}`);
  await assert.rejects(migrate(db, migrations), /newer/);
});

test("deleting a trip deletes everything recorded in it", async () => {
  const db = await legacyDatabase();
  await migrate(db, migrations);
  await db.execAsync("INSERT INTO telemetry_values VALUES ('trip-v2', 1, 'engine.rpm', 2600, 'j1979')");

  await db.execAsync("DELETE FROM trips");
  for (const table of ["telemetry_samples", "telemetry_values", "dtc_events"]) {
    assert.equal(await count(db, table), 0, table);
  }
});

test("v1 and v2 samples still require the fixed fields", async () => {
  const db = await legacyDatabase();
  await migrate(db, migrations);
  await assert.rejects(
    db.execAsync("INSERT INTO telemetry_samples (trip_id, sequence, version) VALUES ('trip-v2', 2, 2)"),
    /CHECK constraint failed/,
  );
});

test("the primary key is the only index of the samples", async () => {
  const db = await legacyDatabase();
  await migrate(db, migrations);
  const indexes = await db.getAllAsync("PRAGMA index_list(telemetry_samples)", []);
  assert.deepEqual(indexes.map(({ origin }) => origin), ["pk"]);
});
