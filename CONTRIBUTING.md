# Cómo contribuir a DriveCore

Esta guía define el flujo de trabajo, las validaciones automáticas y el esquema de versionado de **DriveCore**.

## Regla corta

Nadie hace `git push origin main`. Todo cambio entra por **Pull Request** hacia `main`, vinculado a un issue y con el CI en verde. No existe rama `develop`.

---

## 1. Issue primero

Antes de escribir código, abre o elige un issue en GitHub (ver [docs/roadmap.md](docs/roadmap.md)) usando una de las plantillas disponibles (`Feature`, `Bug`, `Hotfix`, `Chore` o `Release`), con:

- **Milestone** asignado (por ejemplo `M0`–`M5`).
- **Labels** de tipo y área (`enhancement`, `bug`, `tech-debt`, `documentation`, `firmware`, `contracts`, `vehicle-db`, `mobile`, `hardware`, `safety`).

---

## 2. Rama

Todas las ramas nacen de `main` y se integran de vuelta en `main`:

```bash
git switch main
git pull --ff-only origin main
git switch -c feature/16-serializador-v3
```

| Prefijo | Cuándo usarlo | Label requerido en el PR |
| --- | --- | --- |
| `feature/<id>-slug` | Nueva funcionalidad | `enhancement` |
| `bugfix/<id>-slug` | Corrección de defecto | `bug` |
| `hotfix/<id>-slug` | Corrección urgente sobre una versión publicada (genera tag de parche) | `bug` |
| `chore/<id>-slug` | CI, tooling, documentación, deuda técnica, dependencias | `tech-debt` o `documentation` |
| `release/<mayor>.<menor>` | Corte de versión (`CHANGELOG.md` → tag `vX.Y.0`) | opcional (`documentation`) |

- `<id>` es el número del issue sin `#`.
- `slug` en minúsculas con guiones (`a-z`, `0-9`, `-`, `_`, `.`).

---

## 3. Commits (Conventional Commits)

Los commits siguen [Conventional Commits](https://www.conventionalcommits.org/):

```text
<tipo>(<alcance opcional>): <descripción>
```

- **Tipos permitidos:** `feat`, `fix`, `refactor`, `docs`, `test`, `chore`, `ci`, `build`, `perf`, `style`, `revert`.
- **Asunto:** máximo **72 caracteres**; la descripción tras `: ` debe tener al menos **10 caracteres** y explicar **qué cambia**.
- El CI rechaza asuntos vacíos o genéricos (`wip`, `fix`, `cambios`, `test`, `update`, etc.).

```text
bien:  feat(firmware): serialize telemetry-v3 records from catalog
bien:  fix(vehicle-db): reject formulas with undefined variables
mal:   fix: bug
mal:   wip
```

Si ya hiciste push y el CI rechaza un mensaje de commit:

```bash
git rebase -i HEAD~3      # marca 'reword' en los commits a corregir
git push --force-with-lease
```

Nunca uses `--force` a secas, y nunca sobre `main`.

---

## 4. Seguridad automotriz y privacidad

DriveCore se conecta a vehículos reales en marcha. Antes de proponer cambios, revisa [docs/seguridad.md](docs/seguridad.md):

- **Fuera de alcance permanente:** flasheo/reprogramación de ECU, `SecurityAccess` (seed-key), bypass de secure gateways (SGW/SFD), control de actuadores/rutinas o inyección de tramas CAN. Las contribuciones que rompan estos límites no se aceptarán.
- **Sin secretos ni datos personales:** nunca subas tokens, llaves, archivos `.env`, VINs reales, direcciones MAC Bluetooth reales ni capturas `.jsonl` de sesiones con un vehículo real. Gitleaks escanea el historial completo en cada PR.

---

## 5. Verificación local antes de abrir el PR

Ejecuta las mismas comprobaciones que corre el CI:

```bash
# Pruebas de firmware en host, contratos, vehicle-db y mobile
make test test-contracts test-mobile PYTHON="uv run --with-requirements tests/requirements.txt python3"

# Sanitizers de memoria y comportamiento indefinido (ASan + UBSan)
cmake -S tests -B build/cmake-san -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -g"
cmake --build build/cmake-san --parallel
ctest --test-dir build/cmake-san --output-on-failure --no-tests=error

# Linter de Python
uvx ruff check tools tests
```

Si modificaste `firmware/` o `firmware/wokwi.toml`:

```bash
cd firmware && idf.py set-target esp32 && idf.py build
python3 tests/check_wokwi.py firmware
```

---

## 6. Pull Request

Al abrir el PR hacia `main`, la plantilla se carga automáticamente. Completa:

1. **`Closes #<id>`** — obligatorio (salvo en `release/*` si el corte no tiene issue); el `<id>` debe coincidir con el número en el nombre de la rama.
2. **Milestone** — obligatorio; si el issue enlazado tiene milestone, ambos deben coincidir.
3. **Label** — coherente con el prefijo de la rama (ver tabla en la sección 2).
4. **Prueba de regresión** (obligatoria en `bugfix/*` y `hotfix/*`) — completa la línea:
   ```text
   Prueba de regresión: tests/obd_policy_test.c
   ```
   apuntando a un archivo de prueba existente (`tests/*_test.c`, `tests/test_*.py`, `tests/check_*.py` o `mobile/tests/*.test.mjs`).

### Qué valida el CI automáticamente

| Workflow / Job | Qué comprueba |
| --- | --- |
| `PR Checks` | Convención de rama, `Closes #<id>`, milestone, label, Conventional Commits, prueba de regresión (en bugs/hotfixes) y formato de `CHANGELOG.md` (en releases/hotfixes). |
| `CI / tests` | Compilación C11 (`-Wall -Wextra -Werror -pedantic`), `ctest`, esquemas JSON (`telemetry-v1/v2/v3`, `sync-status-v1`, `session-v1`), `vehicle-db` y pruebas de `mobile/`. |
| `CI / sanitizers` | Suite C compilada y ejecutada con **AddressSanitizer + UndefinedBehaviorSanitizer**. |
| `CI / static-analysis` | **`cppcheck`** sobre C y **`ruff`** sobre Python (`tools/`, `tests/`). |
| `CI / esp-idf` | Compilación nativa con `espressif/idf:v5.5.4` y verificación de manifiesto Wokwi. |
| `CI / secrets` | **Gitleaks** sobre todo el historial de git usando `.gitleaks.toml`. |
| `CI / sonarqube` | **SonarQube Cloud**: análisis de C (CFamily), Python y TypeScript, cobertura de código y Quality Gate sobre código nuevo. |

> **Nota:** editar el título, descripción, labels o milestone del PR relanza automáticamente `PR Checks`.

---

## 7. Versionado y releases

DriveCore usa [Versionado Semántico (`vX.Y.Z`)](https://semver.org/lang/es/) y [Keep a Changelog](https://keepachangelog.com/es-ES/1.1.0/) en [CHANGELOG.md](CHANGELOG.md).

### Corte de versión (`release/X.Y`)

1. Crea `release/X.Y` desde `main` (ejemplo: `release/0.1`).
2. En `CHANGELOG.md`, mueve los cambios de `## [Unreleased]` a una nueva cabecera `## [X.Y.0] - AAAA-MM-DD` (debe ser la primera entrada numérica y mayor que el último tag `v*`).
3. Abre el PR hacia `main` y espera a que el CI pase en verde.
4. Al hacer merge a `main`, el workflow `Release` se ejecuta automáticamente:
   - Verifica que el PR proviene de `release/*` o `hotfix/*`.
   - Valida la versión en `CHANGELOG.md` contra los tags existentes.
   - Crea el tag anotado `vX.Y.Z`.
   - Compila el firmware ESP32 con ESP-IDF v5.5.4 y publica el **GitHub Release** con las notas del `CHANGELOG.md`, el paquete del firmware y `SHA256SUMS`.

### Parche urgente (`hotfix/<id>-slug`)

1. Crea `hotfix/<id>-slug` desde `main`.
2. Aplica la corrección con su prueba de regresión y añade arriba en `CHANGELOG.md` la entrada `## [X.Y.Z] - AAAA-MM-DD` (incrementando `Z`).
3. Al fusionar el PR en `main`, `Release` crea automáticamente el tag `vX.Y.Z` y su GitHub Release.
