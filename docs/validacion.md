# De la simulación al vehículo

El prototipo emula los **payloads** del servicio OBD-II `01` (datos en vivo). Para cada solicitud, la ECU ficticia devuelve los bytes que el decodificador recibiría después de extraerlos del transporte.

| Solicitud | Ejemplo de respuesta | Conversión |
| --- | --- | --- |
| `01 0C` | `41 0C 1A F8` | `(256 × A + B) / 4` rpm |
| `01 0D` | `41 0D 34` | `A` km/h |
| `01 05` | `41 05 7E` | `A - 40` °C |

La simulación cubre el intercambio a nivel de aplicación y la salida JSON. El arbitraje, los tiempos de espera del adaptador y el comportamiento eléctrico requieren validación aparte.

## Protocolo verificado en vehículo objetivo

- **Vehículo:** Chevrolet Aveo Family 2014
- **Herramienta de referencia:** Autel MaxiCheck MX900
- **Protocolo detectado:** **EOBD — ISO 14230-4 (KWP2000)** sobre línea K (pin 7 del conector OBD-II)
- **Implicaciones técnicas:**
  - Confirmada la viabilidad con adaptadores ELM327 / Vgate iCar Pro (`ATSP0` automático, o `ATSP5` *fast init* / `ATSP4` *5-baud init*).
  - La cadencia de 1 muestra por segundo (3 PIDs/s) es adecuada para el ancho de banda de KWP2000.
  - En Fase 3 (PCB propia sin Vgate) se requerirá un transceptor **K-Line** (p. ej. L9637D / MC33290), no solo un transceptor CAN.

La función `telemetry_collect` acepta un `obd_transport_t` para leer los tres PIDs con el mismo decodificador.
Para usar ELM327, abre la conexión del adaptador y proporciona un `elm327_link_t` cuya función
`exchange` envíe el comando y lea hasta el prompt `>` con tiempo de espera. Llama a
`elm327_initialize` y pasa `{elm327_request_pid, &link}` como transporte. Cada lectura
espera un único payload para el PID solicitado. Las pruebas usan respuestas simuladas del
adaptador. La demo sigue publicando el JSON de simulación v1.

1. Ejecutar la demo local y usar su salida JSONL para probar los primeros consumidores.
2. Ejecutar el sketch en Wokwi y comprobar el monitor serie. Cuando llegue la placa, cargar el firmware de simulación en banco y comparar las muestras.
3. Confirmar la variante Bluetooth del Vgate iCar Pro y comprobar que el ESP32 pueda conectarse a ella. Un adaptador ELM327 requiere un cliente de comandos y un parser de su salida. Un enlace CAN directo requiere un transceptor y una capa de transporte; la elección depende de los protocolos del vehículo y de la placa.
4. Alimentar el decodificador existente con los payloads del transporte elegido. Probar en banco las respuestas válidas, los PIDs ausentes, las respuestas truncadas y los tiempos de espera. El contrato de telemetría deberá incorporar una fuente real antes de registrar esas muestras.
5. Comparar las mismas tres lecturas con una herramienta de diagnóstico de referencia en el Chevrolet Aveo Family 2014, estacionado, usando solicitudes de lectura. Validar la alimentación y el montaje antes de instalar el dispositivo.

6. Integrar el GNSS por UART, la OLED y la microSD. En banco, comprobar que la captura continúe con el teléfono desconectado y que, tras un corte de alimentación durante una escritura, los registros previamente guardados se puedan recuperar.

La [especificación del producto](producto.md) describe las capacidades posteriores a la prueba de concepto.
