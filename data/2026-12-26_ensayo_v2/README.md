# 2026-12-26_ensayo_v2 — ENSAYO en casa de `medir_alcance.py` (enlace_v2)

**ENSAYO, NO ES UNA MEDIDA.** Interior, con N2 en la batería y N1 en el portátil. Sirve para probar el script y la
reanudación tras un corte. **No usar para el alcance ni para ajustar la propagación.**

Datos en bruto de `tools/medir_alcance.py` con el firmware `firmware/enlace_v2`: N1 iniciador en el portátil,
N2 respondedor autónomo. **No se editan.** Cada línea del log lleva la hora del PC (`HH:MM:SS.mmm > `).
La PER no se guarda aquí: se calcula con `--analizar` y va a `analysis/`.

- Radio: 869,525 MHz, BW 125 kHz, CR 4/5, 32 B; SF y potencia configurada, en `bloques.csv`.
- **Modo de ganancia de recepción:** N1: Boosted (registro 0x08AC = 0x96); N2: Boosted.
- `puntos.csv`: distancias, alturas y notas. `bloques.csv`: parámetros, contadores y validez de cada bloque.
- Coordenadas: no se guardan.

| Fichero | Placa | Primera hora | Última hora | SHA-256 |
|---|---|---|---|---|
| `alcance-N1-261226-145118.log` | N1 | 14:51:18.642 | 15:02:23.692 | `6ee4f163f219291ada92ac0af4b28357a3b16bc119702f293a5e2b00743f383e` |
| `alcance-N1-261226-150311.log` | N1 | 15:03:11.420 | 15:12:56.970 | `91cdbedf895bd2c58786be5ab85e1994c78d818eacb870298a857eee7ddaa5d0` |
| `puntos.csv` | - | - | - | `7e5a104b4b06321c31acd242c30dea54d3acbea5532580b3c04f87baa6e9f263` |
| `bloques.csv` | - | - | - | `361fc3bbb0083b041da1e0e67ed0fa5561e54d0b74d0946a811e03cb364a5a8d` |

Puntos: 2; bloques: 9; no válidos o fallidos: 1.

## Notas del ensayo (añadidas a mano)

- Corte provocado: USB de N1 desenchufado en el bloque 2 del punto 2 (39055, `FALLO`, 10 PING enviados). Se reanudó con un
  log nuevo y el bloque se repitió entero (37336).
- Arranques de N2: 6 antes y después del corte.
- **Los dos puntos estaban a la misma distancia, unos 2 m:** el dato de `puntos.csv` es correcto. `--analizar` los suma como
  una sola distancia. **El ensayo no probó el cambio de distancia.**
- Bloque 39052 (punto 1, bloque 3): `SignalRssiPkt` medio unos 15 dB por debajo de los otros bloques del punto, sin pérdidas.
  Quizá el operador estaba entre las placas. **Sin confirmar.**
- Operador a 1 m de N1, aproximadamente. Cable USB de 1,80 m.
- No se hizo la comprobación junto a N2 (no hay bloque `comprobacion`).
- Este README se ha editado a mano: relanzar `medir_alcance.py` en esta carpeta lo regenera y borra estas notas.
