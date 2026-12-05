#!/usr/bin/env python3
"""Fase B del protocolo de validación: tabla 2 a partir de los logs del monitor de PlatformIO.

Uso:
    python tools/analiza_fase_b.py <carpeta_logs> <tramos.csv> [--fecha AAAA-MM-DD] [--out <csv>]

Entradas:
  - Carpeta con los logs device-monitor-AAMMDD-HHMMSS.log del firmware fw-validacion-v3
    (2f43ad0), grabados con el filtro "time" (cada línea "HH:MM:SS.mmm > texto").
  - tramos.csv con columnas sentido,inicio,fin (p. ej. "N1>N2,12:05:10,12:10:40").
    Las horas son del PC (las del filtro "time"). La fecha se toma del nombre de los logs
    (todos deben ser del mismo día) o de --fecha.

Salida: tabla Markdown por pantalla y CSV (separador ';', UTF-8 con BOM) junto a tramos.csv,
con el nombre fase_b_tabla2.csv (o la ruta de --out). El CSV se sobrescribe en cada ejecución.

Comportamiento del firmware en el que se basa (src/main.cpp de firmware/validacion_v3):
  - El clic de entrada en TX imprime "Start transmit" y transmite por txEU868() sin imprimir
    "Packet #...". Si a continuación aparece "[EU868] TX bloqueada..." no se transmitió; si
    aparece "[Radio] transmit packet failed!", transmit() devolvió error.
  - El paquete del clic lleva el contador actual sin incrementarlo: el primer paquete del bucle
    lleva el mismo contador ("duplicado del clic").
  - "Start transmit" se imprime ANTES de transmit() y "Packet #n sent" DESPUÉS (transmit() es
    bloqueante, ToA = 247,808 ms): el intervalo clic -> primer envío sale ~+248 ms más largo.
  - Las horas son las del PC al recibir cada línea, no millis() de la placa.

Recibidos = paquetes buenos cuyo payload es un contador enviado en la ventana (como mucho tantas
veces como se envió). Los demás paquetes buenos son "Ajenos": columna aparte, con aviso, fuera de
recibidos y de RSSI/SNR. Así perdidos solo puede salir negativo si hay errores de CRC de paquetes
ajenos (un CRC no se puede atribuir); en ese caso se avisa.

Códigos de salida: 0 = correcto; 1 = error en las entradas; 2 = alguna línea [EU868] no coincide.
Solo biblioteca estándar (Python 3.11).
"""
from __future__ import annotations

import argparse
import csv
import re
import statistics
import sys
from dataclasses import dataclass, field
from datetime import date, datetime, time, timedelta
from pathlib import Path

# --- Constantes del protocolo -------------------------------------------------------------

PLACAS = {
    "AC:A7:04:3C:73:90": "N1",
    "AC:A7:04:3C:73:F8": "N2",
    "AC:A7:04:3C:77:40": "N3",
    "AC:A7:04:3C:66:64": "N4",
}

# Línea de arranque del firmware (main.cpp:318-322) = línea del protocolo. Se compara byte a byte
# con el texto de la línea del log, sin la marca de hora "HH:MM:SS.mmm > " ni los \r finales.
REF_EU868 = (b"[EU868] f=868.1 MHz P=13 dBm BW=125.0 kHz SF10 CR4/6 pre12 CRC on | "
             b"PL=4 B ToA=247808 us | factor=120 periodo min=29737 ms")
PREFIJO_EU868_ARRANQUE = b"[EU868] f="

PERIODO_MIN_S = 29.737     # 120 x ToA (247 808 us), redondeado hacia arriba en ms por el firmware
SESGO_CLIC_S = 0.248       # ToA: "Start transmit" se imprime antes de transmit(), "Packet #" después
MARGEN_BORDE_S = 2.0       # avisar de eventos a menos de esto de un borde de la ventana

# Textos literales del firmware (src/main.cpp y src/board_heltec_v3.h)
T_MAC = "EFUSE MAC: "                                                          # board_heltec_v3.h:99
T_START_TX = "Start transmit"                                                  # main.cpp:136
T_TX_BLOQ = "[EU868] TX bloqueada por duty cycle; el bucle TX enviara cuando toque"  # main.cpp:138
T_TX_FALLO = "[Radio] transmit packet failed!"                                 # main.cpp:140
RE_PAQUETE = re.compile(r"^\[Radio\] Packet #(\d+) sent, state (-?\d+)$")      # main.cpp:381
T_RX_DONE = "Radio RX done !"                                                  # main.cpp:406
T_RX_OK = "[Radio] Received packet!"                                           # main.cpp:424
P_PAYLOAD, P_RSSI, P_SNR = "[Payload]  ", "[RSSI]  ", "[SNR]  "               # main.cpp:425-427
T_RX_CRC = "[Radio] CRC error!"                                                # main.cpp:431
P_RSSI_CRC, P_SNR_CRC = "[RSSI-CRC]  ", "[SNR-CRC]  "                         # main.cpp:435-436
RE_RX_ERR = re.compile(r"^\[Radio\] Failed, code (-?\d+)$")                    # main.cpp:440-441

RE_NOMBRE = re.compile(r"^device-monitor-(\d{2})(\d{2})(\d{2})-(\d{2})(\d{2})(\d{2})\.log$")
RE_LINEA = re.compile(rb"^(\d{2}):(\d{2}):(\d{2})\.(\d{3}) > (.*)$", re.DOTALL)
RE_SENTIDO = re.compile(r"^N([1-4])>N([1-4])$")


class ErrorAnalisis(Exception):
    """Error en las entradas: se informa y se termina con código 1."""


# --- Lectura de logs ----------------------------------------------------------------------

@dataclass
class Evento:
    t: datetime
    tipo: str            # arranque, clic_tx, bucle_tx, rx_ok, rx_crc, rx_err
    fichero: str
    linea: int
    datos: dict = field(default_factory=dict)


@dataclass
class Log:
    ruta: Path
    fecha: date
    placa: str
    mac: str
    t_ini: datetime
    t_fin: datetime
    arranques: int
    eu868: list[tuple[int, bool, str]]   # (nº de línea, coincide, detalle)
    eventos: list[Evento]
    avisos: list[str]


def _primer_byte_distinto(a: bytes, b: bytes) -> str:
    for i, (x, y) in enumerate(zip(a, b)):
        if x != y:
            return f"byte {i}: {a[i:i + 12]!r} frente a {b[i:i + 12]!r}"
    return f"longitud {len(a)} frente a {len(b)} B"


def leer_log(ruta: Path) -> Log:
    m = RE_NOMBRE.match(ruta.name)
    if not m:
        raise ErrorAnalisis(f"{ruta.name}: el nombre no es device-monitor-AAMMDD-HHMMSS.log")
    aa, mm, dd, hh, mi, ss = (int(g) for g in m.groups())
    fecha = date(2000 + aa, mm, dd)

    # Líneas con marca de hora. Si la hora retrocede más de 12 h, se ha pasado la medianoche.
    lineas: list[tuple[datetime, bytes, int]] = []
    dia = fecha
    previa = datetime.combine(fecha, time(hh, mi, ss))
    for n, cruda in enumerate(ruta.read_bytes().split(b"\n"), start=1):
        cruda = cruda.rstrip(b"\r")
        ml = RE_LINEA.match(cruda)
        if not ml:
            continue
        h, mn, s, ms = (int(g) for g in ml.groups()[:4])
        t = datetime.combine(dia, time(h, mn, s, ms * 1000))
        if t < previa - timedelta(hours=12):
            dia += timedelta(days=1)
            t += timedelta(days=1)
        previa = t
        lineas.append((t, ml.group(5), n))
    if not lineas:
        raise ErrorAnalisis(f"{ruta.name}: no tiene ninguna línea con marca de hora (filtro 'time')")

    textos = [c.decode("utf-8", errors="replace") for _, c, _ in lineas]

    # Identificación de la placa por la MAC
    macs = {tx[len(T_MAC):].strip() for tx in textos if tx.startswith(T_MAC)}
    if not macs:
        raise ErrorAnalisis(f"{ruta.name}: no hay ninguna línea '{T_MAC.strip()}'; no se puede saber qué placa es")
    if len(macs) > 1:
        raise ErrorAnalisis(f"{ruta.name}: tiene MAC distintas ({', '.join(sorted(macs))})")
    mac = macs.pop()
    if mac not in PLACAS:
        raise ErrorAnalisis(f"{ruta.name}: la MAC {mac} no es de ninguna placa N1-N4")

    # Comprobación byte a byte de las líneas [EU868] de arranque
    eu868 = []
    for _, contenido, n in lineas:
        if contenido.startswith(PREFIJO_EU868_ARRANQUE):
            ok = contenido == REF_EU868
            eu868.append((n, ok, "" if ok else _primer_byte_distinto(contenido, REF_EU868)))

    eventos: list[Evento] = []
    avisos: list[str] = []

    def ev(i: int, tipo: str, **datos) -> None:
        eventos.append(Evento(lineas[i][0], tipo, ruta.name, lineas[i][2], datos))

    def campo(i: int, prefijo: str, conv):
        """Valor de la línea i si empieza por el prefijo exacto; si no, None."""
        if i < len(textos) and textos[i].startswith(prefijo):
            try:
                return conv(textos[i][len(prefijo):].strip())
            except ValueError:
                return None
        return None

    for i, tx in enumerate(textos):
        n = lineas[i][2]
        if tx.startswith(T_MAC):
            ev(i, "arranque")
        elif tx == T_START_TX:
            sig = textos[i + 1] if i + 1 < len(textos) else None
            if sig == T_TX_BLOQ:
                estado = "bloqueada"
            elif sig == T_TX_FALLO:
                estado = "fallida"
            elif sig is None:
                estado = "desconocido"
                avisos.append(f"{ruta.name}:{n}: 'Start transmit' es la última línea; no se sabe si transmitió")
            else:
                estado = "enviada"
            ev(i, "clic_tx", estado=estado)
        elif (mp := RE_PAQUETE.match(tx)):
            ev(i, "bucle_tx", n=int(mp.group(1)), state=int(mp.group(2)))
        elif tx == T_RX_DONE:
            sig = textos[i + 1] if i + 1 < len(textos) else ""
            if not (sig in (T_RX_OK, T_RX_CRC) or RE_RX_ERR.match(sig)):
                avisos.append(f"{ruta.name}:{n}: 'Radio RX done !' sin resultado de readData() detrás")
        elif tx == T_RX_OK:
            payload = campo(i + 1, P_PAYLOAD, int)
            rssi = campo(i + 2, P_RSSI, float)
            snr = campo(i + 3, P_SNR, float)
            if payload is None or rssi is None or snr is None:
                avisos.append(f"{ruta.name}:{n}: paquete recibido sin [Payload]/[RSSI]/[SNR] completos")
            ev(i, "rx_ok", payload=payload, rssi=rssi, snr=snr)
        elif tx == T_RX_CRC:
            ev(i, "rx_crc", rssi=campo(i + 1, P_RSSI_CRC, float), snr=campo(i + 2, P_SNR_CRC, float))
        elif (me := RE_RX_ERR.match(tx)):
            ev(i, "rx_err", code=int(me.group(1)))

    horas = [t for t, _, _ in lineas]
    return Log(ruta, fecha, PLACAS[mac], mac, min(horas), max(horas),
               sum(1 for e in eventos if e.tipo == "arranque"), eu868, eventos, avisos)


def asignar_contador_clics(eventos: list[Evento]) -> list[str]:
    """Pone en cada clic enviado el contador que llevaba (main.cpp:105 y :383).

    El clic transmite transmissionCounter sin incrementarlo, así que lleva el mismo contador que
    el siguiente "Packet #n sent". Si no hay envío del bucle detrás, se usa el estimado: 0 tras
    un arranque, n+1 tras "Packet #n sent".
    """
    avisos = []
    conocido: int | None = None
    for k, e in enumerate(eventos):
        if e.tipo == "arranque":
            conocido = 0
        elif e.tipo == "bucle_tx":
            conocido = e.datos["n"] + 1
        elif e.tipo == "clic_tx" and e.datos["estado"] in ("enviada", "fallida"):
            siguiente = None
            for f in eventos[k + 1:]:
                if f.tipo in ("arranque", "clic_tx"):
                    break
                if f.tipo == "bucle_tx":
                    siguiente = f.datos["n"]
                    break
            if siguiente is not None and conocido is not None and siguiente != conocido:
                avisos.append(f"{e.fichero}:{e.linea}: el clic debería llevar {conocido} pero el "
                              f"siguiente paquete del bucle es #{siguiente}")
            e.datos["n"] = siguiente if siguiente is not None else conocido
    return avisos


# --- Tramos ---------------------------------------------------------------------------------

@dataclass
class Tramo:
    sentido: str
    tx: str
    rx: str
    inicio_txt: str
    inicio: datetime
    fin: datetime


def leer_tramos(ruta: Path, fecha: date) -> list[Tramo]:
    if not ruta.is_file():
        raise ErrorAnalisis(f"no existe el fichero de tramos {ruta}")
    with ruta.open(newline="", encoding="utf-8-sig") as f:
        lector = csv.DictReader(f)
        columnas = [c.strip() for c in (lector.fieldnames or [])]
        if columnas != ["sentido", "inicio", "fin"]:
            raise ErrorAnalisis(f"{ruta.name}: las columnas deben ser sentido,inicio,fin (hay {columnas})")
        tramos = []
        for n, fila in enumerate(lector, start=2):
            fila = {k.strip(): (v or "").strip() for k, v in fila.items()}
            ms = RE_SENTIDO.match(fila["sentido"])
            if not ms or ms.group(1) == ms.group(2):
                raise ErrorAnalisis(f"{ruta.name}:{n}: sentido '{fila['sentido']}' no válido (p. ej. N1>N2)")
            try:
                ini = datetime.combine(fecha, datetime.strptime(fila["inicio"], "%H:%M:%S").time())
                fin = datetime.combine(fecha, datetime.strptime(fila["fin"], "%H:%M:%S").time())
            except ValueError:
                raise ErrorAnalisis(f"{ruta.name}:{n}: las horas deben ser HH:MM:SS") from None
            if fin <= ini:
                raise ErrorAnalisis(f"{ruta.name}:{n}: fin ({fila['fin']}) no es posterior a inicio ({fila['inicio']})")
            tramos.append(Tramo(fila["sentido"], f"N{ms.group(1)}", f"N{ms.group(2)}", fila["inicio"], ini, fin))
    if not tramos:
        raise ErrorAnalisis(f"{ruta.name}: no tiene ningún tramo")
    orden = sorted(tramos, key=lambda t: t.inicio)
    for a, b in zip(orden, orden[1:]):
        if b.inicio <= a.fin:
            raise ErrorAnalisis(f"{ruta.name}: las ventanas {a.sentido} y {b.sentido} se solapan; todas las "
                                "placas usan la sync word 0xAB y no se puede saber quién envió cada paquete")
    return tramos


# --- Cálculo de la tabla 2 --------------------------------------------------------------------

def _stats(valores: list[float]) -> tuple[float | None, float | None, float | None]:
    if not valores:
        return None, None, None
    return min(valores), statistics.fmean(valores), max(valores)


def analizar_tramo(tr: Tramo, eventos: dict[str, list[Evento]], logs: list[Log]) -> dict:
    avisos: list[str] = []
    dentro = lambda e: tr.inicio <= e.t <= tr.fin
    ev_tx = [e for e in eventos[tr.tx] if dentro(e)]
    ev_rx = [e for e in eventos[tr.rx] if dentro(e)]

    for placa in (tr.tx, tr.rx):
        if not any(l.placa == placa and l.t_ini <= tr.inicio and l.t_fin >= tr.fin for l in logs):
            avisos.append(f"ningún log de {placa} cubre toda la ventana")
    if any(l.placa in (tr.tx, tr.rx) and any(not ok for _, ok, _ in l.eu868) for l in logs):
        avisos.append("hay líneas [EU868] que no coinciden en los logs de estas placas")

    # Envíos del emisor
    clics = [e for e in ev_tx if e.tipo == "clic_tx"]
    bucle = [e for e in ev_tx if e.tipo == "bucle_tx"]
    clics_ok = [e for e in clics if e.datos["estado"] == "enviada"]
    bucle_ok = [e for e in bucle if e.datos["state"] == 0]
    enviados = len(clics_ok) + len(bucle_ok)
    for e in clics:
        if e.datos["estado"] == "bloqueada":
            avisos.append(f"clic TX bloqueado por duty cycle a las {e.t:%H:%M:%S} (no cuenta como enviado)")
        elif e.datos["estado"] == "fallida":
            avisos.append(f"clic TX con transmit() fallido a las {e.t:%H:%M:%S} (no cuenta como enviado)")
    for e in bucle:
        if e.datos["state"] != 0:
            avisos.append(f"paquete #{e.datos['n']} con state {e.datos['state']} (no cuenta como enviado)")

    # Intervalos entre intentos de TX consecutivos (todos pasan por txEU868)
    intentos = [e for e in ev_tx if (e.tipo == "clic_tx" and e.datos["estado"] in ("enviada", "fallida"))
                or e.tipo == "bucle_tx"]
    int_bucle, int_clic = [], []
    for a, b in zip(intentos, intentos[1:]):
        d = (b.t - a.t).total_seconds()
        if a.tipo == "bucle_tx" and b.tipo == "bucle_tx":
            int_bucle.append(d)
            if d < PERIODO_MIN_S:
                avisos.append(f"intervalo de {d:.3f} s < {PERIODO_MIN_S} s entre #{a.datos['n']} y #{b.datos['n']}")
        elif a.tipo == "clic_tx" and b.tipo == "bucle_tx":
            int_clic.append(d)
            if d < PERIODO_MIN_S:
                avisos.append(f"clic -> primer envío de {d:.3f} s < {PERIODO_MIN_S} s (el real es ~{SESGO_CLIC_S} s menor)")
        elif d < PERIODO_MIN_S:
            avisos.append(f"intervalo de {d:.3f} s < {PERIODO_MIN_S} s entre envíos de las {a.t:%H:%M:%S} y {b.t:%H:%M:%S}")

    # Recepción
    rx_ok = [e for e in ev_rx if e.tipo == "rx_ok"]
    rx_crc = [e for e in ev_rx if e.tipo == "rx_crc"]
    rx_err = [e for e in ev_rx if e.tipo == "rx_err"]
    # Contadores enviados en la ventana (con repeticiones: el clic duplica el del primer envío del bucle)
    enviados_n: dict[int, int] = {}
    for e in clics_ok + bucle_ok:
        if e.datos.get("n") is None:
            avisos.append(f"no se sabe el contador del clic de las {e.t:%H:%M:%S} (el log no empieza en un "
                          "arranque); su paquete se contará como ajeno")
        else:
            enviados_n[e.datos["n"]] = enviados_n.get(e.datos["n"], 0) + 1

    # Recibidos = paquetes buenos cuyo payload es un contador enviado en la ventana, como mucho tantas
    # veces como se envió. El resto son ajenos: no entran en recibidos ni en RSSI/SNR.
    rx_propios, ajenos, usados = [], [], {}
    for e in rx_ok:
        c = e.datos["payload"]
        if c is not None and usados.get(c, 0) < enviados_n.get(c, 0):
            usados[c] = usados.get(c, 0) + 1
            rx_propios.append(e)
        else:
            ajenos.append(e)
            if c is None:
                avisos.append(f"paquete ajeno a las {e.t:%H:%M:%S}: sin [Payload] legible")
            elif c in enviados_n:
                avisos.append(f"paquete ajeno a las {e.t:%H:%M:%S}: contador {c} recibido más veces de las "
                              "que se envió")
            else:
                avisos.append(f"paquete ajeno a las {e.t:%H:%M:%S}: contador {c}, que el emisor no envió en la ventana")

    recibidos, crc = len(rx_propios), len(rx_crc)
    perdidos = enviados - recibidos - crc
    per = (perdidos + crc) / enviados if enviados else None
    if rx_err:
        avisos.append(f"{len(rx_err)} recepciones con otro error ([Radio] Failed, code ...), incluidas en perdidos")
    if perdidos < 0:
        # Solo puede pasar si hay errores de CRC de paquetes ajenos (un CRC no se puede atribuir).
        avisos.append(f"perdidos negativo ({perdidos}): hay más errores de CRC que paquetes sin recibir")

    rssi = _stats([e.datos["rssi"] for e in rx_propios if e.datos["rssi"] is not None])
    snr = _stats([e.datos["snr"] for e in rx_propios if e.datos["snr"] is not None])

    # Saltos en la secuencia de contadores recibidos (solo los propios)
    recibidos_n = [e.datos["payload"] for e in rx_propios]
    saltos, duplicados_clic = [], []
    for k in range(1, len(recibidos_n)):
        p, c = recibidos_n[k - 1], recibidos_n[k]
        if c == p + 1:
            continue
        if c == p:
            duplicados_clic.append(c)     # repetido y enviado dos veces: solo lo explica el clic
        elif c > p + 1:
            saltos.append(f"{p}->{c} ({c - p - 1})")
        else:
            saltos.append(f"{p}->{c} (retroceso)")
    txt_saltos = "; ".join(saltos) if saltos else "ninguno"
    if duplicados_clic:
        txt_saltos += "; duplicado del clic: " + ", ".join(map(str, duplicados_clic))

    # El receptor no debería transmitir dentro de la ventana
    tx_del_rx = [e for e in ev_rx if (e.tipo == "clic_tx" and e.datos["estado"] == "enviada") or e.tipo == "bucle_tx"]
    if tx_del_rx:
        avisos.append(f"el receptor {tr.rx} transmite {len(tx_del_rx)} vez/veces dentro de la ventana")

    # Eventos cerca de los bordes
    margen = timedelta(seconds=MARGEN_BORDE_S)
    for e in intentos + rx_ok + rx_crc + rx_err:
        if e.t - tr.inicio < margen or tr.fin - e.t < margen:
            hora = e.t.strftime("%H:%M:%S.%f")[:-3]
            avisos.append(f"evento a menos de {MARGEN_BORDE_S:g} s de un borde ({e.tipo} a las {hora})")

    return {
        "Sentido": tr.sentido,
        "Hora de inicio": tr.inicio_txt,
        "Enviados": enviados,
        "Recibidos": recibidos,
        "Errores CRC": crc,
        "Perdidos": perdidos,
        "PER": per,
        "Ajenos": len(ajenos),
        "RSSI mín (dBm)": rssi[0], "RSSI medio (dBm)": rssi[1], "RSSI máx (dBm)": rssi[2],
        "SNR mín (dB)": snr[0], "SNR medio (dB)": snr[1], "SNR máx (dB)": snr[2],
        "Intervalo mín bucle (s)": min(int_bucle) if int_bucle else None,
        "Clic -> primer envío (s, +~248 ms)": min(int_clic) if int_clic else None,
        "Saltos": txt_saltos,
        "Avisos": avisos,
    }


# --- Salida ----------------------------------------------------------------------------------

COLUMNAS = ["Sentido", "Hora de inicio", "Enviados", "Recibidos", "Errores CRC", "Perdidos", "PER", "Ajenos",
            "RSSI mín (dBm)", "RSSI medio (dBm)", "RSSI máx (dBm)", "SNR mín (dB)", "SNR medio (dB)",
            "SNR máx (dB)", "Intervalo mín bucle (s)", "Clic -> primer envío (s, +~248 ms)", "Saltos", "Avisos"]
DECIMALES = {"PER": 4, "Intervalo mín bucle (s)": 3, "Clic -> primer envío (s, +~248 ms)": 3}


def fmt(col: str, v) -> str:
    if v is None:
        return "-"
    if isinstance(v, float):
        return f"{v:.{DECIMALES.get(col, 2)}f}"
    if isinstance(v, list):
        return " | ".join(v) if v else ""
    return str(v)


def md_tabla(cabecera: list[str], filas: list[list[str]]) -> str:
    esc = lambda s: s.replace("|", "\\|")
    out = ["| " + " | ".join(map(esc, cabecera)) + " |", "|" + "---|" * len(cabecera)]
    out += ["| " + " | ".join(map(esc, f)) + " |" for f in filas]
    return "\n".join(out)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Fase B: tabla 2 a partir de los logs del monitor de PlatformIO.")
    ap.add_argument("logs", type=Path, help="carpeta con device-monitor-AAMMDD-HHMMSS.log")
    ap.add_argument("tramos", type=Path, help="CSV con columnas sentido,inicio,fin")
    ap.add_argument("--fecha", help="fecha de los tramos (AAAA-MM-DD); por defecto, la de los logs")
    ap.add_argument("--out", type=Path, help="CSV de salida (por defecto, fase_b_tabla2.csv junto a tramos.csv)")
    args = ap.parse_args(argv)

    try:
        if not args.logs.is_dir():
            raise ErrorAnalisis(f"{args.logs} no es una carpeta")
        rutas = sorted(args.logs.glob("device-monitor-*.log"))
        if not rutas:
            raise ErrorAnalisis(f"{args.logs}: no hay ficheros device-monitor-*.log")
        logs = [leer_log(r) for r in rutas]

        if args.fecha:
            try:
                fecha = date.fromisoformat(args.fecha)
            except ValueError:
                raise ErrorAnalisis("--fecha debe ser AAAA-MM-DD") from None
        else:
            fechas = {l.fecha for l in logs}
            if len(fechas) != 1:
                raise ErrorAnalisis("los logs son de varios días (" + ", ".join(map(str, sorted(fechas)))
                                    + "); indica la fecha de los tramos con --fecha")
            fecha = fechas.pop()
        tramos = leer_tramos(args.tramos, fecha)

        eventos: dict[str, list[Evento]] = {p: [] for p in PLACAS.values()}
        avisos_generales = []
        for l in logs:
            eventos[l.placa].extend(l.eventos)
            avisos_generales.extend(l.avisos)
        for p in eventos:
            eventos[p].sort(key=lambda e: e.t)
            avisos_generales.extend(asignar_contador_clics(eventos[p]))
        for tr in tramos:
            for placa in (tr.tx, tr.rx):
                if not any(l.placa == placa for l in logs):
                    raise ErrorAnalisis(f"tramo {tr.sentido}: no hay ningún log de {placa}")
    except ErrorAnalisis as e:
        print(f"ERROR: {e}", file=sys.stderr)
        return 1

    # Ficheros
    print(f"## Ficheros ({len(logs)})\n")
    filas_f = []
    for l in logs:
        ok = sum(1 for _, o, _ in l.eu868 if o)
        filas_f.append([l.ruta.name, l.placa, l.mac, str(l.arranques), f"{ok}/{len(l.eu868)}",
                        f"{l.t_ini:%H:%M:%S} - {l.t_fin:%H:%M:%S}"])
    print(md_tabla(["Fichero", "Placa", "MAC", "Arranques", "[EU868] OK", "Cubre"], filas_f))
    mal_eu868 = False
    for l in logs:
        if not l.eu868:
            print(f"\nAVISO: {l.ruta.name} no tiene ninguna línea [EU868] de arranque")
        for n, ok, detalle in l.eu868:
            if not ok:
                mal_eu868 = True
                print(f"\nERROR [EU868]: {l.ruta.name}:{n} no coincide con la del protocolo ({detalle})")
    if avisos_generales:
        print("\nAvisos de lectura:")
        for a in avisos_generales:
            print(f"- {a}")

    # Tabla 2
    resultados = [analizar_tramo(tr, eventos, logs) for tr in tramos]
    print(f"\n## Tabla 2 (fecha {fecha}, periodo mínimo {PERIODO_MIN_S} s)\n")
    cab_md = [c for c in COLUMNAS if c != "Avisos"] + ["Avisos"]
    filas_md = []
    for r in resultados:
        fila = [fmt(c, r[c]) for c in COLUMNAS if c != "Avisos"]
        fila[COLUMNAS.index("PER")] = "-" if r["PER"] is None else f"{100 * r['PER']:.1f} %"
        fila.append(str(len(r["Avisos"])))
        filas_md.append(fila)
    print(md_tabla(cab_md, filas_md))
    for r in resultados:
        if r["Avisos"]:
            print(f"\nAvisos {r['Sentido']} ({r['Hora de inicio']}):")
            for a in r["Avisos"]:
                print(f"- {a}")

    # CSV
    salida = args.out or args.tramos.parent / "fase_b_tabla2.csv"
    with salida.open("w", newline="", encoding="utf-8-sig") as f:
        w = csv.writer(f, delimiter=";")
        w.writerow(COLUMNAS)
        for r in resultados:
            w.writerow([fmt(c, r[c]) if r[c] is not None else "" for c in COLUMNAS])
    print(f"\nCSV escrito en {salida}")
    return 2 if mal_eu868 else 0


if __name__ == "__main__":
    sys.exit(main())
