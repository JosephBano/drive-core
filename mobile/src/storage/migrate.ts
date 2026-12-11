import type { SqlDatabase } from "./database";

/**
 * Lleva la base a la última versión. Se llama cada vez que la app la abre.
 *
 * `migrations` es el contenido de `migrations/*.sql` en orden. `PRAGMA user_version` guarda
 * cuántas se aplicaron; una base anterior a este mecanismo tiene 0 y ya contiene las tablas de
 * la primera, que por eso usa `IF NOT EXISTS`.
 *
 * Las migraciones corren con las claves foráneas activas. Una que rehaga `trips` con `DROP TABLE`
 * borraría en cascada todas las muestras: antes hay que cambiar esta función para desactivarlas.
 */
export async function migrate(db: SqlDatabase, migrations: readonly string[]): Promise<void> {
  // Fuera de la transacción: dentro, SQLite ignora este PRAGMA.
  await db.execAsync("PRAGMA foreign_keys = ON");

  const [row] = await db.getAllAsync<{ user_version: number }>("PRAGMA user_version", []);
  const current = row?.user_version ?? 0;
  if (current > migrations.length) {
    throw new Error(`Database version ${current} is newer than this app (${migrations.length})`);
  }

  for (let version = current + 1; version <= migrations.length; version++) {
    await db.withTransactionAsync(async () => {
      await db.execAsync(migrations[version - 1]!);
      await db.execAsync(`PRAGMA user_version = ${version}`);
    });
  }
}
