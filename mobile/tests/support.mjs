import { readdirSync, readFileSync } from "node:fs";
import { DatabaseSync } from "node:sqlite";

const migrationsDir = new URL("../src/storage/migrations/", import.meta.url);
const fixturesDir = new URL("../../tests/fixtures/", import.meta.url);

export const migrations = readdirSync(migrationsDir)
  .filter((name) => name.endsWith(".sql"))
  .sort()
  .map((name) => readFileSync(new URL(name, migrationsDir), "utf8"));

export function fixture(name) {
  return readFileSync(new URL(name, fixturesDir), "utf8").trim().split("\n").map((line) => JSON.parse(line));
}

/** SQLite real con la interfaz de la app. Como en el teléfono, las claves foráneas parten desactivadas. */
export function openDatabase() {
  const db = new DatabaseSync(":memory:", { enableForeignKeyConstraints: false });
  return {
    async execAsync(sql) {
      db.exec(sql);
    },
    async runAsync(sql, params) {
      return { changes: Number(db.prepare(sql).run(...params).changes) };
    },
    async getAllAsync(sql, params) {
      return db.prepare(sql).all(...params).map((row) => ({ ...row }));
    },
    async withTransactionAsync(task) {
      db.exec("BEGIN");
      try {
        await task();
        db.exec("COMMIT");
      } catch (error) {
        db.exec("ROLLBACK");
        throw error;
      }
    },
  };
}

export async function count(db, table) {
  return (await db.getAllAsync(`SELECT COUNT(*) AS n FROM ${table}`, []))[0].n;
}
