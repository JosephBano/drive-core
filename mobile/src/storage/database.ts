export type SqlValue = string | number | null;

/** Operaciones de SQLite que usa la app, con las firmas de `expo-sqlite`. */
export interface SqlDatabase {
  execAsync(sql: string): Promise<void>;
  runAsync(sql: string, params: SqlValue[]): Promise<{ changes: number }>;
  getAllAsync<T>(sql: string, params: SqlValue[]): Promise<T[]>;
  /**
   * En `expo-sqlite`, las consultas simultáneas sobre la misma conexión entran en la transacción
   * abierta y dos transacciones a la vez fallan. La app debe ponerlas en cola.
   * `withExclusiveTransactionAsync` no sirve tal cual: abre otra conexión, sin el
   * `PRAGMA foreign_keys` de `migrate`.
   */
  withTransactionAsync(task: () => Promise<void>): Promise<void>;
}
