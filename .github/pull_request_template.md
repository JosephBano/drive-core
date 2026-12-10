## Qué cambia

Una o dos frases en lenguaje claro explicando el propósito del cambio.

## Issue

<!-- Obligatorio salvo en ramas release/*. Debe coincidir con el <id> de la rama. -->
Closes #

## Cómo probar

Pasos concretos para verificar el cambio:

1.
2.

## Prueba de regresión

<!-- Obligatorio en bugfix/* y hotfix/*. Indica la ruta relativa del archivo de prueba (ej. tests/obd_policy_test.c). -->
Prueba de regresión:

## Notas adicionales

Decisiones técnicas, impacto en contratos/catálogo o puntos a revisar con lupa.

## Checklist

- [ ] La rama sigue la convención (`feature/<id>-slug`, `bugfix/<id>-slug`, `hotfix/<id>-slug`, `chore/<id>-slug` o `release/<mayor>.<menor>`)
- [ ] Milestone asignado (coincidente con el del issue)
- [ ] Label de tipo asignado (`enhancement`, `bug`, `tech-debt` o `documentation`)
- [ ] Respeta los límites de seguridad de `docs/seguridad.md`
- [ ] Sin secretos, tokens, `.env`, VINs reales, MACs reales ni capturas `.jsonl`
- [ ] Pruebas locales y CI en verde
