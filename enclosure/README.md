# Carcasa 3D (DriveCore Enclosure v0)

Modelo paramétrico en OpenSCAD pensado para impresión FDM sin soportes en una **Elegoo Neptune 4 Pro** (`225 × 225 × 225 mm`).

> **Estado:** borrador paramétrico v0 con medidas de referencia. Antes de imprimir la carcasa definitiva para el vehículo, mide los módulos físicos con un calibrador (*pie de rey*) y ajusta las variables al inicio de [drivecore_case.scad](drivecore_case.scad).

## Qué incluye el diseño (`drivecore_case.scad`)
- **Dimensiones exteriores aproximadas:** `100.8 × 72.8 × 38.8 mm` (cabe sobrado en la cama de `225 × 225 mm`).
- **Base (`base`):**
  - 4 postes internos para tornillos **M3** de cierre.
  - Soportes elevados para ESP32 DevKitC v4.
  - Recorte izquierdo para USB / alimentación.
  - Recorte derecho para acceso externo a la tarjeta **microSD**.
  - Recorte frontal para el interruptor deslizante **MUTE**.
  - Ranuras traseras de ventilación pasiva.
- **Tapa (`lid`):**
  - Labio perimetral de encaje con holgura de `0.35 mm`.
  - Ventana para pantalla **OLED 0.96" I²C (SSD1306)** + 4 postes internos M2.
  - Rejilla acústica de 5 orificios para el **buzzer**.

## Cómo exportar a `.stl`
1. Instala [OpenSCAD](https://openscad.org/) y abre `enclosure/drivecore_case.scad`.
2. Cambia `render_part` según lo que necesites:
   - `"both"`: base y tapa acostadas en `Z = 0` listas para laminar juntas.
   - `"base"` o `"lid"`: exportar cada pieza por separado.
   - `"assembly"`: vista ensamblada para revisar encajes.
3. Pulsa **F6** (Render) y luego **File → Export → Export as STL**.

## Recomendaciones de impresión (Elegoo Neptune 4 Pro)

| Uso | Filamento | Boquilla | Cama | Notas |
| --- | --- | --- | --- | --- |
| Prueba de encaje en escritorio | **PLA** | 205–215 °C | 60 °C | **No usar dentro del auto** (se deforma a ~55–60 °C). |
| Prototipo funcional en cabina | **PETG** | 235–245 °C | 75–80 °C | Sin cerramiento; ideal para consola o zona con sombra. |
| Carcasa definitiva automotriz | **ASA** | 245–255 °C | 95–105 °C | Soporta sol directo (~95–100 °C + UV). Usar *brim* de 6–8 mm y evitar corrientes de aire. |

- **Boquilla:** `0.4 mm`
- **Altura de capa:** `0.20 mm`
- **Paredes (perímetros):** `3–4` (con pared de `2.4 mm` queda sólida)
- **Relleno (infill):** `20–25%` (Gyroid o Grid)
- **Soportes:** **No necesarios** imprimiendo en la orientación `"both"` (la tapa ya viene invertida sobre la cama).
