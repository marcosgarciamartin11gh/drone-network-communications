#!/usr/bin/env python3
"""Análisis de una sesión de tools/barrido_enlace.py (firmware/enlace_v1): PER, RSSI, SNR, ToA, RTT y tasas.

Uso:
    python tools/analiza_barrido.py <carpeta_sesion> [--out analysis/<nombre>.csv]

Entrada: carpeta con los dos logs enlace-N?-AAMMDD-HHMMSS.log y la copia del plan (plan_*.csv). Solo se lee.
Salida: tablas y avisos por pantalla y, con --out, un CSV (separador ';', UTF-8 con BOM).

Una fila por punto y sentido, emparejando los dos logs por (cfg, seq). I = iniciador, R = respondedor:
  - I>R (PING): enviados = "TX,PING,OK" en el log de I; recibidos = "RX,PING,OK" en el de R.
  - R>I (PONG): enviados = "TX,PONG,OK" en el log de R; recibidos = "RX,PONG,OK" en el de I.
  - Errores CRC = "RX,...,CRC". R los anota sin seq (la cabecera no es fiable): se cuentan, no se emparejan.
  - Perdidos = enviados - recibidos - errores CRC (incluye los errores de cabecera, ERR_RX:HDR).
  - PER = 1 - recibidos/enviados (un error de CRC cuenta como error), con intervalo de Wilson al 95 %.
  - No enviados: paquetes que no llegaron a salir. NO son pérdidas y no entran en la PER.
      PING: N del plan - enviados.   PONG: PING enviados - PONG enviados (PING no recibido, DUTY, ERR_TX).
  - RSSI y SNR: los mide el receptor de cada sentido, solo con paquetes recibidos OK.
    Las desviaciones típicas son muestrales (n - 1).
  - RTT: lo mide I (vuelta de startTransmit(PING) -> RxDone(PONG)); va en la fila R>I.
  - Tasa en el aire = 8*L/ToA_teórico; tasa sostenida = 8*L/(factor*ToA_teórico). L es el paquete entero,
    con los 7 B de cabecera de enlace_v1. Es la tasa de UNA placa y no descuenta la PER.

Descuadres (código de salida 2):
  - falta END, o sus "enviados"/"pong_ok" no coinciden con las líneas EV de I;
  - los dos logs se contradicen. END solo resume lo que ve I: si falta una línea "RX,PING,OK" en el log
    de R, END sigue cuadrando y solo se nota porque hay un PONG de un PING "no recibido".
El resto de anomalías son avisos y no cambian el código de salida.

Códigos de salida: 0 = correcto; 1 = error en las entradas; 2 = descuadre.
Solo biblioteca estándar (Python 3.12). leer_plan() y el ToA se importan de barrido_enlace.py, y md_tabla()
de analiza_fase_b.py: importarlos no abre puertos (pyserial solo se carga dentro de importar_serial()).
"""
from __future__ import annotations

import argparse
import csv
import math
import re
import statistics
import sys
from collections import Counter
from dataclasses import dataclass, field
from pathlib import Path

sys.dont_write_bytecode = True      # que importar no deje tools/__pycache__/
sys.path.insert(0, str(Path(__file__).resolve().parent))
from analiza_fase_b import md_tabla  # noqa: E402
from barrido_enlace import ErrorEntrada, Punto, leer_plan  # noqa: E402

Z95 = statistics.NormalDist().inv_cdf(0.975)

RE_NOMBRE = re.compile(r"^enlace-(N[1-4])-(\d{6}-\d{6})\.log$")
RE_LINEA = re.compile(r"^\d{2}:\d{2}:\d{2}\.\d{3} > (.*)$")
RE_END = re.compile(r"^END,(\d+),enviados=(\d+),pong_ok=(\d+)$")
RE_EU868 = re.compile(r"^\[EU868\] cfg=(\d+) rol=([IR]) f=(\d+)\.(\d{3}) MHz P=(-?\d+) dBm BW=(\d+) kHz SF(\d+) "
                      r"CR4/(\d+) .*\| L=(\d+) B ToA=(\d+) us \| factor=(\d+) periodo min=\d+ ms$")
RE_RES = re.compile(r"^(OK|CRC|TIMEOUT|DUTY|AJENO:\w+|ERR_TX:[\w-]+|ERR_RX:[\w-]+)$")

# Campos de EV (cabecera de firmware/enlace_v1/src/main.cpp:18)
CAMPOS_EV = ["ev", "ms", "rol", "cfg", "seq", "dir", "tipo", "res", "rssi", "snr", "rssi_rem", "snr_rem",
             "toa_med_us", "toa_teo_us", "prep_us", "rtt_us", "turn_us", "rxon_us", "len"]
CAMPOS_FLOAT = ("rssi", "snr", "rssi_rem", "snr_rem")
CAMPOS_INT = ("seq", "toa_med_us", "toa_teo_us", "prep_us", "rtt_us", "turn_us", "rxon_us", "len")
# Campos que el firmware rellena siempre en los eventos OK
OBLIGATORIOS_OK = {("TX", "PING"): ("seq", "toa_med_us", "toa_teo_us", "prep_us", "rxon_us", "len"),
                   ("TX", "PONG"): ("seq", "toa_med_us", "toa_teo_us", "prep_us", "turn_us", "len"),
                   ("RX", "PING"): ("seq", "rssi", "snr", "len"),
                   ("RX", "PONG"): ("seq", "rssi", "snr", "rssi_rem", "snr_rem", "rtt_us", "len")}

ARRANQUE = ("ESP-ROM:", "rst:", "boardInit", "EFUSE MAC:", "#enlace_v1 listo")
CONOCIDAS = ("OK,", "#DUTY ", "#ID,", "#STATUS,", "#ordenes:", "[Radio] begin()", "[TCXO] solicitado",
             "Build:", "SPIWP:", "mode:", "load:", "entry ")


@dataclass
class Log:
    """Contenido útil de un log. Cada evento EV es un dict con CAMPOS_EV más 'linea' (número de línea)."""
    placa: str
    ruta: Path
    rol: str = ""
    eventos: list[dict] = field(default_factory=list)
    end: dict[int, tuple[int, int]] = field(default_factory=dict)      # cfg -> (enviados, pong_ok)
    eu868: dict[int, tuple[int, ...]] = field(default_factory=dict)    # cfg -> parámetros impresos


def leer_ev(texto: str) -> dict:
    """Convierte una línea EV. Lanza ValueError si está mal formada."""
    partes = texto.split(",")
    if len(partes) != len(CAMPOS_EV):
        raise ValueError(f"{len(partes)} campos en vez de {len(CAMPOS_EV)}")
    e: dict = dict(zip(CAMPOS_EV, partes))
    e["ms"], e["cfg"] = int(e["ms"]), int(e["cfg"])
    for c in CAMPOS_INT:
        e[c] = int(e[c]) if e[c] else None
    for c in CAMPOS_FLOAT:
        e[c] = float(e[c]) if e[c] else None
    if e["rol"] not in ("I", "R") or e["dir"] not in ("TX", "RX") or e["tipo"] not in ("PING", "PONG", "?"):
        raise ValueError("rol, dir o tipo desconocido")
    if not RE_RES.match(e["res"]):
        raise ValueError(f"resultado desconocido '{e['res']}'")
    if e["res"] == "OK":
        if (e["rol"], e["dir"], e["tipo"]) not in (("I", "TX", "PING"), ("I", "RX", "PONG"),
                                                   ("R", "RX", "PING"), ("R", "TX", "PONG")):
            raise ValueError("combinación de rol, dir y tipo imposible")
        vacios = [c for c in OBLIGATORIOS_OK[(e["dir"], e["tipo"])] if e[c] is None]
        if vacios:
            raise ValueError(f"faltan campos: {', '.join(vacios)}")
    return e


def leer_log(ruta: Path, placa: str, avisos: list[str]) -> Log:
    log = Log(placa, ruta)
    hay_cfg = False
    datos = ruta.read_bytes().decode("utf-8", errors="replace")
    for n, cruda in enumerate(datos.split("\n"), 1):
        cruda = cruda.rstrip("\r")
        if not cruda:
            continue
        donde = f"{ruta.name}:{n}"
        m = RE_LINEA.match(cruda)
        if not m:
            avisos.append(f"{donde}: línea sin hora del PC: {cruda!r}")
            continue
        t = m.group(1).rstrip("\r")
        if not t:
            continue
        if t.startswith("OK,CFG,"):
            hay_cfg = True
        if t.startswith("EV,"):
            try:
                e = leer_ev(t)
            except ValueError as err:
                avisos.append(f"{donde}: EV mal formada ({err}): {t!r}")
                continue
            e["linea"] = n
            log.eventos.append(e)
        elif t.startswith("END,"):
            m = RE_END.match(t)
            if not m:
                avisos.append(f"{donde}: END mal formada: {t!r}")
            elif int(m.group(1)) in log.end:
                avisos.append(f"{donde}: END repetido del punto {m.group(1)}; se usa el primero")
            else:
                log.end[int(m.group(1))] = (int(m.group(2)), int(m.group(3)))
        elif t.startswith("[EU868]"):
            m = RE_EU868.match(t)
            if not m:
                avisos.append(f"{donde}: [EU868] mal formada: {t!r}")
                continue
            cfg, _, mhz, khz, *resto = m.groups()
            if int(cfg) in log.eu868:
                avisos.append(f"{donde}: el punto {cfg} se ha arrancado más de una vez")
            log.eu868[int(cfg)] = (int(mhz) * 1000 + int(khz), *map(int, resto))
        elif t.startswith(ARRANQUE):
            cuando = "a mitad de sesión" if hay_cfg else "antes de la primera CFG"
            avisos.append(f"{donde}: ARRANQUE de la placa {cuando}: {t!r}")
        elif t.startswith(("#AVISO", "#ERROR", "ERR")) or "AVISO" in t:
            avisos.append(f"{donde}: {t}")
        elif not t.startswith(CONOCIDAS):
            avisos.append(f"{donde}: línea no reconocida (¿cortada?): {t!r}")
    roles = {e["rol"] for e in log.eventos}
    if len(roles) != 1:
        raise ErrorEntrada(f"{ruta.name}: no se puede saber el rol de {placa} (roles en las EV: {sorted(roles)})")
    log.rol = roles.pop()
    return log


def abrir_sesion(carpeta: Path, avisos: list[str]) -> tuple[Log, Log, list[Punto]]:
    if not carpeta.is_dir():
        raise ErrorEntrada(f"no existe la carpeta {carpeta}")
    logs = [(m, r) for r in sorted(carpeta.glob("*.log")) if (m := RE_NOMBRE.match(r.name))]
    if len(logs) != 2 or logs[0][0][1] == logs[1][0][1] or logs[0][0][2] != logs[1][0][2]:
        raise ErrorEntrada(f"{carpeta}: se esperaban dos logs enlace-N?-AAMMDD-HHMMSS.log, de dos placas y con la "
                           f"misma marca; hay: {', '.join(r.name for _, r in logs) or 'ninguno'}")
    planes = sorted(carpeta.glob("plan_*.csv"))
    if len(planes) != 1:
        raise ErrorEntrada(f"{carpeta}: se esperaba una copia del plan (plan_*.csv) y hay {len(planes)}. "
                           "barrido_enlace.py la escribe al terminar: ¿sigue en marcha?")
    puntos = leer_plan(planes[0])
    leidos = {log.rol: log for log in (leer_log(r, m[1], avisos) for m, r in logs)}
    if set(leidos) != {"I", "R"}:
        raise ErrorEntrada("los dos logs tienen el mismo rol: hace falta un iniciador y un respondedor")
    return leidos["I"], leidos["R"], puntos


def wilson(errores: int, n: int) -> tuple[float | None, float | None]:
    """Intervalo de Wilson al 95 % (sin corrección de continuidad) para la proporción errores/n."""
    if n == 0:
        return None, None
    p, z2 = errores / n, Z95 ** 2
    centro = (p + z2 / (2 * n)) / (1 + z2 / n)
    semi = Z95 / (1 + z2 / n) * math.sqrt(p * (1 - p) / n + z2 / (4 * n * n))
    # En los extremos el límite es exactamente 0 o 1; se fija para evitar residuos de coma flotante
    return (0.0 if errores == 0 else centro - semi), (1.0 if errores == n else centro + semi)


def resumen(nombre: str, unidad: str, valores: list[float]) -> dict:
    return {f"{nombre} medio ({unidad})": statistics.fmean(valores) if valores else None,
            f"{nombre} desv ({unidad})": statistics.stdev(valores) if len(valores) > 1 else None,
            f"{nombre} mín ({unidad})": min(valores, default=None),
            f"{nombre} máx ({unidad})": max(valores, default=None)}


def analizar_punto(p: Punto, ini: Log, resp: Log, avisos: list[str], descuadres: list[str]) -> list[dict]:
    pre = f"punto {p.id}"
    ev_i = [e for e in ini.eventos if e["cfg"] == p.id]
    ev_r = [e for e in resp.eventos if e["cfg"] == p.id]
    if not ev_i and not ev_r:
        avisos.append(f"{pre}: FALTA en los logs (ninguna línea EV)")

    # Parámetros que imprimió cada placa, contra los del plan
    esperado = (p.f_khz, p.pot_dbm, p.bw_khz, p.sf, p.cr, p.len_b, p.toa, p.factor)
    for log in (ini, resp):
        if p.id not in log.eu868:
            avisos.append(f"{pre}: {log.placa} no tiene línea [EU868]")
        elif log.eu868[p.id] != esperado:
            avisos.append(f"{pre}: [EU868] de {log.placa} no coincide con el plan "
                          f"(f, P, BW, SF, CR, L, ToA, factor): {log.eu868[p.id]} != {esperado}")

    def por_seq(log: Log, evs: list[dict], dir_: str, tipo: str) -> dict[int, dict]:
        """Eventos OK por seq, sin repetidos (se queda el primero)."""
        d: dict[int, dict] = {}
        for e in evs:
            if (e["dir"], e["tipo"], e["res"]) != (dir_, tipo, "OK"):
                continue
            donde = f"{pre}: {log.placa} línea {e['linea']}, {dir_} {tipo} seq {e['seq']}"
            if e["seq"] in d:
                avisos.append(f"{donde}: seq DUPLICADO; se usa el primero")
                continue
            if not 0 <= e["seq"] < p.n:
                avisos.append(f"{donde}: seq fuera de [0, {p.n - 1}]")
            if e["len"] != p.len_b or (dir_ == "TX" and e["toa_teo_us"] != p.toa):
                avisos.append(f"{donde}: longitud o ToA teórico distintos de los del plan")
            d[e["seq"]] = e
        return d

    ping_tx, pong_rx = por_seq(ini, ev_i, "TX", "PING"), por_seq(ini, ev_i, "RX", "PONG")
    ping_rx, pong_tx = por_seq(resp, ev_r, "RX", "PING"), por_seq(resp, ev_r, "TX", "PONG")
    ping_crc = sum(e["dir"] == "RX" and e["res"] == "CRC" for e in ev_r)
    seqs_crc = [e["seq"] for e in ev_i if e["dir"] == "RX" and e["res"] == "CRC"]
    pong_crc = sum(s in pong_tx for s in seqs_crc)
    if pong_crc != len(seqs_crc):
        avisos.append(f"{pre}: {len(seqs_crc) - pong_crc} error(es) de CRC en {ini.placa} sin PONG enviado con ese "
                      "seq (¿paquete ajeno?); no se cuentan")

    # Otros resultados (ajenos, errores de cabecera o de radio): solo se avisa
    for log, evs in ((ini, ev_i), (resp, ev_r)):
        for r, k in sorted(Counter(e["res"] for e in evs if e["res"].startswith(("AJENO", "ERR_"))).items()):
            avisos.append(f"{pre}: {log.placa} registró {k} x {r}")

    # Cuadre con END
    if p.id not in ini.end:
        descuadres.append(f"{pre}: falta END en el log de {ini.placa}")
    else:
        for nombre, end, ev in zip(("enviados", "pong_ok"), ini.end[p.id], (len(ping_tx), len(pong_rx))):
            if end != ev:
                descuadres.append(f"{pre}: END dice {nombre}={end}, pero hay {ev} líneas EV en {ini.placa}")

    # Coherencia entre los dos logs
    intentos_pong = {e["seq"]: e["res"] for e in ev_r if e["dir"] == "TX" and e["tipo"] == "PONG"}
    for texto, malos in (
        (f"PING recibido en {resp.placa} sin TX en {ini.placa}", set(ping_rx) - set(ping_tx)),
        (f"PONG recibido en {ini.placa} sin TX en {resp.placa}", set(pong_rx) - set(pong_tx)),
        (f"{resp.placa} intentó el PONG de un PING sin línea de recepción", set(intentos_pong) - set(ping_rx)),
        (f"{resp.placa} recibió el PING y no hay ningún evento de su PONG", set(ping_rx) - set(intentos_pong)),
    ):
        if malos:
            descuadres.append(f"{pre}: {texto}: seq {', '.join(map(str, sorted(malos)))}")

    # Por qué no salió cada PONG
    causas = Counter()
    for s in set(ping_tx) - set(pong_tx):
        causas[intentos_pong.get(s, "sin evento" if s in ping_rx else "PING no recibido").split(":")[0]] += 1

    filas = []
    for tx_log, rx_log, tx, rx, crc, no_env, causa in (
        (ini, resp, ping_tx, ping_rx, ping_crc, p.n - len(ping_tx), ""),
        (resp, ini, pong_tx, pong_rx, pong_crc, len(set(ping_tx) - set(pong_tx)),
         ", ".join(f"{k}: {v}" for k, v in sorted(causas.items()))),
    ):
        sentido = f"{tx_log.placa}>{rx_log.placa}"
        env = len(tx)
        ok = [e for s, e in rx.items() if s in tx]      # los que no tienen TX ya van en descuadres
        perdidos = env - len(ok) - crc
        if perdidos < 0:
            avisos.append(f"{pre} {sentido}: perdidos = {perdidos}: hay errores de CRC de paquetes ajenos")
        li, ls = wilson(env - len(ok), env)
        toa_med = [e["toa_med_us"] for e in tx.values()]
        rtt = [e["rtt_us"] / 1000 for e in ok if e["rtt_us"] is not None]
        filas.append({
            "Punto": p.id, "Sentido": sentido, "Nota": p.nota, "f (kHz)": p.f_khz, "BW (kHz)": p.bw_khz, "SF": p.sf,
            "CR": f"4/{p.cr}", "P (dBm)": p.pot_dbm, "L (B)": p.len_b, "N plan": p.n,
            "Enviados": env, "Recibidos": len(ok), "Errores CRC": crc, "Perdidos": perdidos,
            "No enviados": no_env, "Causa no enviados": causa,
            "PER": 1 - len(ok) / env if env else None, "PER inf 95%": li, "PER sup 95%": ls,
            **resumen("RSSI", "dBm", [e["rssi"] for e in ok]), **resumen("SNR", "dB", [e["snr"] for e in ok]),
            "ToA teórico (us)": p.toa, "ToA medido medio (us)": statistics.fmean(toa_med) if toa_med else None,
            "RTT medio (ms)": statistics.fmean(rtt) if rtt else None,
            "RTT desv (ms)": statistics.stdev(rtt) if len(rtt) > 1 else None,
            "Tasa aire (bit/s)": 8 * p.len_b / (p.toa / 1e6),
            "Tasa sostenida (bit/s)": 8 * p.len_b / (p.factor * p.toa / 1e6),
        })
    return filas


DECIMALES = {"PER": 4, "PER inf 95%": 4, "PER sup 95%": 4, "ToA medido medio (us)": 1, "RTT medio (ms)": 3,
             "RTT desv (ms)": 3, "Tasa aire (bit/s)": 1, "Tasa sostenida (bit/s)": 1}


def fmt(col: str, v) -> str:
    if v is None:
        return ""
    return f"{v:.{DECIMALES.get(col, 2)}f}" if isinstance(v, float) else str(v)


def imprimir(filas: list[dict]) -> None:
    def tabla(titulo: str, cols: list[str]) -> None:
        print(f"\n## {titulo}\n")
        print(md_tabla(cols, [[fmt(c, f[c]) or "-" for c in cols] for f in filas]))

    tabla("Recuentos y PER", ["Punto", "Sentido", "f (kHz)", "BW (kHz)", "SF", "CR", "P (dBm)", "L (B)", "Enviados",
                              "Recibidos", "Errores CRC", "Perdidos", "No enviados", "Causa no enviados", "PER",
                              "PER inf 95%", "PER sup 95%"])
    tabla("RSSI y SNR", ["Punto", "Sentido"] + [c for c in filas[0] if c.startswith(("RSSI", "SNR"))])
    tabla("Tiempos y tasas", ["Punto", "Sentido", "ToA teórico (us)", "ToA medido medio (us)", "RTT medio (ms)",
                              "RTT desv (ms)", "Tasa aire (bit/s)", "Tasa sostenida (bit/s)"])


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Análisis de una sesión de barrido_enlace.py.")
    ap.add_argument("sesion", type=Path, help="carpeta con los dos logs enlace-*.log y plan_*.csv")
    ap.add_argument("--out", type=Path, help="CSV de salida (fuera de la carpeta de la sesión)")
    args = ap.parse_args(argv)
    try:
        if args.out and args.out.resolve().is_relative_to(args.sesion.resolve()):
            raise ErrorEntrada("--out no puede estar en la carpeta de la sesión: lo derivado va a analysis/")
        avisos: list[str] = []
        descuadres: list[str] = []
        ini, resp, puntos = abrir_sesion(args.sesion, avisos)
        print(f"Sesión {args.sesion}: iniciador {ini.placa}, respondedor {resp.placa}, {len(puntos)} puntos")
        extra = {e["cfg"] for log in (ini, resp) for e in log.eventos} - {p.id for p in puntos}
        if extra:
            avisos.append(f"hay eventos de puntos que no están en el plan: {sorted(extra)}")
        filas = [f for p in puntos for f in analizar_punto(p, ini, resp, avisos, descuadres)]
        imprimir(filas)
        for titulo, lista in (("Avisos", avisos), ("DESCUADRES", descuadres)):
            print(f"\n{titulo}: {len(lista) or 'ninguno'}")
            for a in lista:
                print(f"- {a}")
        if args.out:
            with args.out.open("w", newline="", encoding="utf-8-sig") as f:
                w = csv.writer(f, delimiter=";")
                w.writerow(filas[0])
                w.writerows([fmt(c, v) for c, v in fila.items()] for fila in filas)
            print(f"\nCSV escrito en {args.out}")
        return 2 if descuadres else 0
    except (ErrorEntrada, OSError) as e:
        print(f"ERROR: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
