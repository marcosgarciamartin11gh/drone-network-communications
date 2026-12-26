#!/usr/bin/env python3
"""Medida de alcance en campo abierto con firmware/enlace_v2: N1 en el portátil y N2 autónoma.

Uso:
    python tools/medir_alcance.py                       medir (carpeta data/AAAA-MM-DD_alcance_v1)
    python tools/medir_alcance.py --referencia          referencia a 2,04 m (data/AAAA-MM-DD_referencia_v2)
    python tools/medir_alcance.py --analizar <carpeta> --out analysis/<nombre>.csv

Un RECORRIDO es una pasada por todos los puntos con un SF (se cambia en N2: PRG 2 s). En cada punto se lanzan 4
bloques a -9 dBm, moviendo N1 un poco entre ellos, y en SF7 se ofrece un bloque extra a 13 dBm.

PER por sentido. E = PING enviados; R = PING recibidos por N2; D = PONG bloqueados por duty; X = PONG con error
de TX; P = PONG válidos en N1.
  ida (N1>N2) = 1 - R/E      vuelta (N2>N1) = 1 - P/(R - D - X)      ida y vuelta = 1 - P/E
R, D y X salen del RESUMEN que N2 manda al cerrar el bloque. Si fallan los 5 cierres, los últimos PING sin PONG
quedan sin aclarar y la PER por sentido se da como INTERVALO [mín, máx]. Ese intervalo no es el de Wilson.
Un bloque en el que cambia el contador de arranques de N2 NO es válido y no entra en ningún resultado.

Señal. Por paquete se conservan los tres valores crudos del SX1262: RssiPkt (señal + ruido), SnrPkt y SignalRssiPkt.
La magnitud principal es SignalRssiPkt: es lo que registró enlace_v1 como "RSSI" (getRSSI() de RadioLib 7.8.1), así que
con ella se compara con potencia_v1 y se ajusta la propagación. Los datos de v1 no se corrigen. Solo como CONTRASTE se
calcula P = RssiPkt - 10*log10(1 + 10^(-SNR/10)). Los valores de ida solo se conocen si también llegó el PONG.

Coordenadas: por defecto NO se guardan en ningún fichero (el repositorio es público); solo sirven para calcular la
distancia. Guardarlas exige --con-coordenadas (coordenadas.csv).

Códigos de salida: 0 = correcto; 1 = error en las entradas o en el entorno; 2 = la medida se ha interrumpido o, al
analizar, el log no cuadra con bloques.csv.
Requiere Python 3.12 y, para medir, pyserial (tools/requirements.txt).
"""
from __future__ import annotations

import argparse
import csv
import hashlib
import math
import os
import random
import re
import statistics
import sys
import time
from dataclasses import dataclass, field
from datetime import datetime
from pathlib import Path

sys.dont_write_bytecode = True      # que importar no deje tools/__pycache__/
sys.path.insert(0, str(Path(__file__).resolve().parent))
from analiza_barrido import wilson  # noqa: E402
from analiza_fase_b import PLACAS  # noqa: E402
from barrido_enlace import (VID_SILABS, ErrorEntrada, Placa, horas_log, importar_serial, orden,  # noqa: E402
                            preguntar_mac, toa_us)

# --- Constantes: las mismas que firmware/enlace_v2/src/config_enlace.h ------------------------------
BW_KHZ, CR, LEN_B, FACTOR, MARGEN_CICLO_MS = 125, 5, 32, 12, 100
CIERRE_INTENTOS, POT_CIERRE_DBM = 5, 13
FLAG_BLOQUE, FLAG_BOOSTED, FLAG_NVS = 1, 2, 4
RXGAIN_BOOSTED = "0x96"
N_DEFECTO = {7: 25, 10: 15}
N_EXTRA, N_COMPROBACION, N_REFERENCIA = 25, 5, 30
POT_BASE, POT_EXTRA = -9, 13
BLOQUES_POR_PUNTO = 4
PER_MAX_PCT = 10            # criterio de alcance: PER <= 10 %
DESVIO_AVISO_DB = 10        # aviso si el SignalRssiPkt medio de un bloque se aparta más de la mediana de los otros
D_REFERENCIA_M = 2.04
PLAN_REFERENCIA = [(7, -9), (7, 0), (7, 13), (10, -9)]
TABLA_V1 = Path("analysis/2026-12-23_potencia_v1.csv")

CAMPOS_EV = ["ev", "ms", "rol", "bloque", "seq", "dir", "tipo", "res", "rssi_pkt", "snr", "sig_rssi",
             "rem_rssi_pkt", "rem_snr", "rem_sig_rssi", "ping_rx", "pong_duty", "pong_err", "arranques", "flags",
             "pot", "toa_med_us", "toa_teo_us", "prep_us", "rtt_us", "turn_us", "rxon_us", "len"]
CAMPOS_TXT = ("ev", "rol", "dir", "tipo", "res")
CAMPOS_FLOAT = ("rssi_pkt", "snr", "sig_rssi", "rem_rssi_pkt", "rem_snr", "rem_sig_rssi")
COL_PUNTOS = ["punto", "recorrido", "sf", "distancia_m", "origen", "h_n1_m", "h_n2_m", "hora", "notas"]
COL_BLOQUES = ["bloque", "punto", "recorrido", "uso", "rep", "sf", "p_dbm", "p_resp_dbm", "n", "inicio", "fin",
               "validez", "enviados", "pong_ok", "cierre", "ping_rx", "pong_duty", "pong_err", "arranques",
               "ganancia_n2", "log", "detalle"]
COL_COORD = ["punto", "lat_n1", "lon_n1", "lat_n2", "lon_n2"]
RE_LINEA = re.compile(r"^\d{2}:\d{2}:\d{2}\.\d{3} > (.*)$")
SENTIDOS = {"ida": "N1>N2", "vuelta": "N2>N1"}


# === Cálculos (los mismos en directo y con --analizar) ===============================================

def leer_ev(linea: str) -> dict | None:
    """Línea EV -> diccionario (None si no es un EV completo)."""
    v = linea.split(",")
    if v[0] != "EV" or len(v) != len(CAMPOS_EV):
        return None
    try:
        return {c: (x if c in CAMPOS_TXT else None if x == "" else float(x) if c in CAMPOS_FLOAT else int(x))
                for c, x in zip(CAMPOS_EV, v)}
    except ValueError:
        return None


def potencia_senal(rssi_pkt: float, snr: float) -> float:
    """Contraste de SignalRssiPkt (dBm): quita el ruido de RssiPkt con la SNR. NO aplicar a SignalRssiPkt."""
    return rssi_pkt - 10 * math.log10(1 + 10 ** (-snr / 10))


@dataclass
class Cuenta:
    """Paquetes perdidos de un sentido: entre perd_min y perd_max de entre tot_min y tot_max emitidos."""
    recibidos_min: int = 0
    recibidos_max: int = 0
    emitidos_min: int = 0
    emitidos_max: int = 0

    def __add__(self, o: "Cuenta") -> "Cuenta":
        return Cuenta(self.recibidos_min + o.recibidos_min, self.recibidos_max + o.recibidos_max,
                      self.emitidos_min + o.emitidos_min, self.emitidos_max + o.emitidos_max)

    @property
    def exacta(self) -> bool:
        return self.recibidos_min == self.recibidos_max and self.emitidos_min == self.emitidos_max

    # Ida: emitidos fijo y recibidos incierto. Vuelta: recibidos fijo y emitidos incierto.
    @property
    def mejor(self) -> tuple[int, int]:
        """(perdidos, emitidos) en el caso más favorable."""
        return self.emitidos_min - self.recibidos_max, self.emitidos_min

    @property
    def peor(self) -> tuple[int, int]:
        return self.emitidos_max - self.recibidos_min, self.emitidos_max

    def per(self) -> tuple[float | None, float | None]:
        (k1, n1), (k2, n2) = self.mejor, self.peor
        return (k1 / n1 if n1 else None), (k2 / n2 if n2 else None)

    def cumple(self) -> bool | None:
        """¿PER <= 10 %? None = no se puede saber. Con enteros, para no depender del redondeo."""
        (k1, n1), (k2, n2) = self.mejor, self.peor
        if n2 and n1 and 100 * k2 <= PER_MAX_PCT * n2:
            return True
        if n1 and 100 * k1 > PER_MAX_PCT * n1:
            return False
        return None

    def texto(self) -> str:
        a, b = self.per()
        if self.exacta:
            if a is None:
                return "— (N2 no emitió ningún PONG)"
            k, n = self.mejor
            lo, hi = wilson(k, n)
            return f"{pct(a)} ({k}/{n}; Wilson 95 % {pct(lo)}–{pct(hi)})"
        if a is None:
            return "sin determinar"
        return f"INTERVALO {pct(a)}–{pct(b)} (faltan datos: ningún cierre respondido)"


def pct(x: float) -> str:
    return f"{100 * x:.1f} %".replace(".", ",")


@dataclass
class Bloque:
    """Resultado de un bloque a partir de sus eventos EV del iniciador."""
    enviados: int = 0
    pong_ok: int = 0
    cierre: bool = False
    totales: dict | None = None         # ping_rx, pong_duty, pong_err del RESUMEN o del último PONG
    ida: Cuenta = field(default_factory=Cuenta)
    vuelta: Cuenta = field(default_factory=Cuenta)
    arranques: list[int] = field(default_factory=list)      # valores distintos, por orden
    boosted_n2: bool | None = None
    nvs_n2: bool | None = None
    medidas: dict[str, list[tuple[int, float, float, float]]] = field(     # sentido -> (seq, RssiPkt, SNR, SignalRssi)
        default_factory=lambda: {"ida": [], "vuelta": []})
    avisos: list[str] = field(default_factory=list)


def calcular_bloque(eventos: list[dict]) -> Bloque:
    b = Bloque()
    seqs = [e["seq"] for e in eventos if (e["dir"], e["tipo"], e["res"]) == ("TX", "PING", "OK")]
    pongs = [e for e in eventos if (e["dir"], e["tipo"], e["res"]) == ("RX", "PONG", "OK")]
    resumen = [e for e in eventos if (e["dir"], e["tipo"], e["res"]) == ("RX", "RESUMEN", "OK")]
    b.enviados, b.pong_ok, b.cierre = len(seqs), len(pongs), bool(resumen)

    for e in pongs + resumen:
        if e["arranques"] not in b.arranques:
            b.arranques.append(e["arranques"])
    respuestas = pongs + resumen
    if respuestas:
        b.boosted_n2 = all(e["flags"] & FLAG_BOOSTED for e in respuestas)
        b.nvs_n2 = all(e["flags"] & FLAG_NVS for e in respuestas)

    # RSSI, SNR y P: solo de PING y PONG. Los paquetes de cierre no cuentan.
    for e in pongs:
        b.medidas["ida"].append((e["seq"], e["rem_rssi_pkt"], e["rem_snr"], e["rem_sig_rssi"]))
        b.medidas["vuelta"].append((e["seq"], e["rssi_pkt"], e["snr"], e["sig_rssi"]))

    ultimo = resumen[-1] if resumen else max(pongs, key=lambda e: e["seq"]) if pongs else None
    sin_aclarar = 0 if resumen else sum(s > ultimo["seq"] for s in seqs) if ultimo else len(seqs)
    if ultimo:
        b.totales = {c: ultimo[c] for c in ("ping_rx", "pong_duty", "pong_err")}
    r = b.totales["ping_rx"] if ultimo else 0
    emit = r - (b.totales["pong_duty"] + b.totales["pong_err"] if ultimo else 0)
    b.ida = Cuenta(r, r + sin_aclarar, b.enviados, b.enviados)
    b.vuelta = Cuenta(b.pong_ok, b.pong_ok, emit, emit + sin_aclarar)

    if not resumen:
        b.avisos.append(f"los {CIERRE_INTENTOS} cierres han fallado: la PER por sentido es un intervalo"
                        if ultimo else "ninguna respuesta de N2: la PER por sentido no se puede determinar")
    if r > b.enviados or emit < b.pong_ok:
        b.avisos.append(f"DESCUADRE: enviados {b.enviados}, recibidos por N2 {r}, emitidos {emit}, PONG {b.pong_ok}")
    if b.totales and b.totales["pong_duty"]:
        b.avisos.append(f"{b.totales['pong_duty']} PONG no emitidos por duty cycle (no son pérdidas de radio)")
    if b.boosted_n2 is False:
        b.avisos.append("N2 indica que Rx Boosted NO está comprobado")
    if b.nvs_n2 is False:
        b.avisos.append("N2 no puede guardar en la flash: el contador de arranques no es fiable")
    return b


def validez(b: Bloque, arranque_previo: int | None) -> tuple[str, str]:
    """('OK' | 'NO VALIDO', detalle). Un reinicio de N2 pone a cero sus contadores."""
    if len(b.arranques) > 1 or (b.arranques and arranque_previo is not None and b.arranques[0] != arranque_previo):
        serie = ([arranque_previo] if arranque_previo is not None else []) + b.arranques
        return "NO VALIDO", "N2 se ha reiniciado (arranques " + " > ".join(map(str, dict.fromkeys(serie))) + ")"
    if any(a.startswith("DESCUADRE") for a in b.avisos):
        return "NO VALIDO", next(a for a in b.avisos if a.startswith("DESCUADRE"))
    return "OK", ""


def resumen_senal(valores: list[tuple[int, float, float, float]]) -> dict[str, tuple[float, float]]:
    """Magnitud -> (media, mínimo). Medias en dB, solo de los paquetes recibidos."""
    if not valores:
        return {}
    cols = {"SignalRssiPkt": [v[3] for v in valores], "SNR": [v[2] for v in valores],
            "RssiPkt": [v[1] for v in valores], "P contraste": [potencia_senal(v[1], v[2]) for v in valores]}
    return {k: (statistics.fmean(x), min(x)) for k, x in cols.items()}


@dataclass
class Alcance:
    texto: str
    distancia_m: float | None
    avisos: list[str]


def calcular_alcance(puntos: dict[float, tuple[Cuenta, int]]) -> Alcance:
    """Mayor distancia con PER <= 10 % si todas las menores también cumplen. puntos: distancia -> (suma, n.º bloques)."""
    if not puntos:
        return Alcance("sin datos", None, [])
    ds = sorted(puntos)
    estados = [puntos[d][0].cumple() for d in ds]
    avisos = [f"{metros(d)}: solo {puntos[d][1]} de {BLOQUES_POR_PUNTO} bloques válidos"
              for d in ds if puntos[d][1] < BLOQUES_POR_PUNTO]
    corte = next((i for i, e in enumerate(estados) if e is not True), None)
    if corte is None:
        return Alcance(f"al menos {metros(ds[-1])}", ds[-1], avisos)
    if estados[corte] is None:
        avisos.append(f"{metros(ds[corte])}: no se puede saber si PER <= {PER_MAX_PCT} %; el alcance se corta ahí")
    despues = [metros(d) for d, e in zip(ds[corte + 1:], estados[corte + 1:]) if e]
    if despues:
        avisos.append(f"NO MONÓTONO: {metros(ds[corte])} no cumple, pero sí {', '.join(despues)}")
    if corte == 0:
        que = "menos de" if estados[0] is False else "sin determinar: ya en"
        return Alcance(f"{que} {metros(ds[0])}", None, avisos)
    return Alcance(metros(ds[corte - 1]), ds[corte - 1], avisos)


def metros(d: float) -> str:
    return f"{d:g} m".replace(".", ",")


def distancia_gps(lat1: float, lon1: float, lat2: float, lon2: float) -> float:
    """Distancia en metros por la fórmula del haversine (radio medio 6 371 008,8 m)."""
    f1, f2 = math.radians(lat1), math.radians(lat2)
    a = math.sin((f2 - f1) / 2) ** 2 + math.cos(f1) * math.cos(f2) * math.sin(math.radians(lon2 - lon1) / 2) ** 2
    return 2 * 6371008.8 * math.asin(math.sqrt(a))


def ciclo_s(sf: int) -> float:
    return FACTOR * toa_us(sf, BW_KHZ, CR, LEN_B) / 1e6 + MARGEN_CICLO_MS / 1000


# === Sesión en disco =================================================================================

def guardar_csv(ruta: Path, columnas: list[str], filas: list[dict]) -> None:
    """Escribe el CSV entero en un temporal y lo sustituye de una vez: un corte no deja el fichero a medias."""
    tmp = ruta.with_suffix(".tmp")
    with tmp.open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=columnas, lineterminator="\n")
        w.writeheader()
        w.writerows(filas)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, ruta)


def leer_csv(ruta: Path) -> list[dict]:
    if not ruta.is_file():
        return []
    with ruta.open(newline="", encoding="utf-8") as f:
        return list(csv.DictReader(f))


class Sesion:
    def __init__(self, carpeta: Path, titulo: str, con_coordenadas: bool = False):
        self.carpeta, self.titulo, self.con_coordenadas = carpeta, titulo, con_coordenadas
        carpeta.mkdir(parents=True, exist_ok=True)
        self.puntos = leer_csv(carpeta / "puntos.csv")
        self.bloques = leer_csv(carpeta / "bloques.csv")
        self.coord = leer_csv(carpeta / "coordenadas.csv")
        self.ganancia_n1 = "sin leer"
        self.puerto = ""

    def id_bloque_libre(self) -> int:
        """Aleatorio al empezar y luego de uno en uno, para no repetir el que N2 tenga en memoria."""
        usados = {int(b["bloque"]) for b in self.bloques}
        if getattr(self, "_ultimo", None) is None:
            self._ultimo = random.randrange(65536)
        while True:
            self._ultimo = (self._ultimo + 1) % 65536
            if self._ultimo not in usados:
                return self._ultimo

    def ultimo_arranque(self) -> int | None:
        return next((int(b["arranques"]) for b in reversed(self.bloques) if b["arranques"] != ""), None)

    def validos(self, punto: str, uso: str = "principal") -> list[dict]:
        return [b for b in self.bloques if b["punto"] == punto and b["uso"] == uso and b["validez"] == "OK"]

    def guardar(self) -> None:
        guardar_csv(self.carpeta / "puntos.csv", COL_PUNTOS, self.puntos)
        guardar_csv(self.carpeta / "bloques.csv", COL_BLOQUES, self.bloques)
        if self.coord:              # solo hay si se ha pedido --con-coordenadas en esta sesión o en la que se reanuda
            guardar_csv(self.carpeta / "coordenadas.csv", COL_COORD, self.coord)
        self.escribir_readme()

    def escribir_readme(self) -> None:
        gan2 = sorted({b["ganancia_n2"] for b in self.bloques if b["ganancia_n2"]}) or ["sin leer"]
        l = [f"# {self.carpeta.name} — {self.titulo}", "",
             "Datos en bruto de `tools/medir_alcance.py` con el firmware `firmware/enlace_v2`: N1 iniciador en el portátil,",
             "N2 respondedor autónomo. **No se editan.** Cada línea del log lleva la hora del PC (`HH:MM:SS.mmm > `).",
             "La PER no se guarda aquí: se calcula con `--analizar` y va a `analysis/`.", "",
             "- Radio: 869,525 MHz, BW 125 kHz, CR 4/5, 32 B; SF y potencia configurada, en `bloques.csv`.",
             f"- **Modo de ganancia de recepción:** N1: {self.ganancia_n1}; N2: {', '.join(gan2)}.",
             "- `puntos.csv`: distancias, alturas y notas. `bloques.csv`: parámetros, contadores y validez de cada bloque.",
             "- Coordenadas: " + ("guardadas en `coordenadas.csv` (`--con-coordenadas`)."
                                  if self.coord else "no se guardan."), "",
             "| Fichero | Placa | Primera hora | Última hora | SHA-256 |", "|---|---|---|---|---|"]
        ficheros = sorted(self.carpeta.glob("*.log")) + [self.carpeta / n for n in ("puntos.csv", "bloques.csv")]
        if self.coord:
            ficheros.append(self.carpeta / "coordenadas.csv")
        for f in ficheros:
            h0, h1 = horas_log(f) if f.suffix == ".log" else ("-", "-")
            sha = hashlib.sha256(f.read_bytes()).hexdigest()
            l.append(f"| `{f.name}` | {'N1' if f.suffix == '.log' else '-'} | {h0} | {h1} | `{sha}` |")
        malos = [b for b in self.bloques if b["validez"] != "OK"]
        l += ["", f"Puntos: {len(self.puntos)}; bloques: {len(self.bloques)}; no válidos o fallidos: {len(malos)}.", ""]
        tmp = self.carpeta / "README.tmp"
        tmp.write_text("\n".join(l), encoding="utf-8", newline="\n")
        os.replace(tmp, self.carpeta / "README.md")


# === Diálogo =========================================================================================

def preguntar(texto: str, opciones: str = "sn", defecto: str = "") -> str:
    """Pregunta de una letra. opciones: letras válidas."""
    while True:
        r = input(f"{texto} [{'/'.join(opciones)}]{f' ({defecto})' if defecto else ''}: ").strip().lower() or defecto
        if r in list(opciones):
            return r


def preguntar_numero(texto: str, minimo: float, maximo: float) -> float:
    while True:
        try:
            v = float(input(f"{texto}: ").strip().replace(",", "."))
        except ValueError:
            continue
        if minimo <= v <= maximo:
            return v
        print(f"  Tiene que estar entre {minimo:g} y {maximo:g}.")


def preguntar_coordenadas(texto: str) -> tuple[float, float]:
    """'12.3456, 98.7654' en grados decimales (con punto decimal)."""
    while True:
        v = input(f"{texto} (lat, lon en grados decimales): ").split(",")
        try:
            lat, lon = (float(x) for x in v)
        except ValueError:
            continue
        if abs(lat) <= 90 and abs(lon) <= 180:
            return lat, lon


# === Medida ==========================================================================================

class Interrumpida(Exception):
    """N1 no responde o se ha desconectado: no se puede seguir."""


MARCA_CORTE = "#CORTE"          # la pone el lector en la cola detrás de la última línea recibida
MARCA_REINICIO = "EFUSE MAC:"   # primera línea propia del firmware al arrancar: si sale en un bloque, N1 se ha reiniciado


class PlacaN1(Placa):
    """Placa cuyo corte de puerto se anuncia DENTRO de la cola, en orden con las líneas.

    No se usa el evento 'reinicio' de Placa: se activa fuera de la cola y podía verse antes que las últimas líneas.
    """

    def _leer(self) -> None:
        try:
            super()._leer()     # vuelve al fallar el puerto, con todas las líneas ya en la cola
        finally:
            self.cola.put(MARCA_CORTE)


class Medidor:
    def __init__(self, sesion: Sesion, n1: Placa, args):
        self.s, self.n1, self.args = sesion, n1, args
        self.arranque: int | None = None
        self.gps_n2: tuple[float, float] | None = None
        self.h_n2: float | None = None
        # Bloque -> sentido -> SignalRssiPkt medio. Al reanudar, los bloques anteriores se leen de sus logs.
        self.senal = {bid: self.medias(calcular_bloque(ev)) for bid, ev in leer_eventos(sesion.carpeta).items()}

    @staticmethod
    def medias(b: Bloque) -> dict[str, float]:
        return {s: statistics.fmean(x[3] for x in v) for s, v in b.medidas.items() if v}

    def avisar_senal(self, fila: dict) -> None:
        """Avisa si la señal del bloque se aparta de la de los otros del mismo punto y potencia. No cambia su validez."""
        if fila["validez"] != "OK" or not fila["punto"]:        # sin punto = comprobación junto a N2
            return
        otros = [self.senal.get(int(x["bloque"]), {}) for x in self.s.bloques
                 if x is not fila and x["validez"] == "OK" and x["punto"] == fila["punto"]
                 and int(x["p_dbm"]) == fila["p_dbm"]]
        for s, media in self.senal[fila["bloque"]].items():
            v = [o[s] for o in otros if s in o]
            if v and abs(media - (mediana := statistics.median(v))) > DESVIO_AVISO_DB:
                print(f"     AVISO: {SENTIDOS[s]}: SignalRssiPkt medio {media:.1f} dBm, a {media - mediana:+.1f} dB de la mediana "
                      f"({mediana:.1f} dBm) de los otros bloques del punto ({len(v)}).\n"
                      "            Mira qué ha pasado y anótalo. El bloque sigue siendo válido.")

    # --- Un bloque ---
    def lanzar(self, sf: int, pot: int, n: int, uso: str, punto: str = "", recorrido: str = "", rep: int = 1) -> dict:
        """Lanza un bloque, lo muestra en directo, lo guarda y devuelve su fila de bloques.csv."""
        bid = self.s.id_bloque_libre()
        fila = dict.fromkeys(COL_BLOQUES, "")
        fila.update(bloque=bid, punto=punto, recorrido=recorrido, uso=uso, rep=rep, sf=sf, p_dbm=pot, p_resp_dbm=pot, n=n,
                    inicio=datetime.now().strftime("%H:%M:%S"), validez="FALLO", log=self.n1.ruta_log.name)
        print(f"\nBloque {bid} ({uso}, SF{sf}, {pot} dBm configurados, n = {n}; unos {n * ciclo_s(sf):.0f} s)")
        if uso != "comprobacion" and pot == POT_CIERRE_DBM:
            print("  A 13 dBm el cierre no tiene margen extra: va a la misma potencia que el bloque.")
        eventos: list[dict] = []
        error = None
        try:
            self.n1.vaciar()
            r = orden(self.n1, f"CFG,{bid},{sf},{pot},{pot},{n}", f"OK,CFG,{bid},", "ERR,CFG")
            campos = dict(c.split("=", 1) for c in r.split(",") if "=" in c)
            if int(campos["toa_us"]) != toa_us(sf, BW_KHZ, CR, LEN_B):
                raise RuntimeError(f"ToA del firmware {campos['toa_us']} us distinto del calculado")
            if campos["rxgain"] != RXGAIN_BOOSTED:
                raise RuntimeError(f"RXGAIN de N1 {campos['rxgain']}, se esperaba {RXGAIN_BOOSTED}")
            orden(self.n1, "START", f"OK,START,{bid}", "ERR,START")
            limite = time.monotonic() + 1.5 * (n + CIERRE_INTENTOS) * ciclo_s(sf) + 30
            while True:         # todo se decide por el orden de la cola: si END sale antes que la marca, ha terminado
                linea = self.n1.esperar(("EV,", f"END,{bid},", MARCA_CORTE, MARCA_REINICIO), 0.5)
                if linea is None:
                    if time.monotonic() > limite:
                        raise RuntimeError("N1 no ha terminado el bloque a tiempo")
                    continue
                if linea.startswith("END,"):
                    break
                if linea.startswith((MARCA_CORTE, MARCA_REINICIO)):
                    raise RuntimeError("N1 se ha desconectado a mitad de bloque" if linea.startswith(MARCA_CORTE)
                                       else "N1 se ha reiniciado a mitad de bloque")
                e = leer_ev(linea)
                if e and e["bloque"] == bid:
                    eventos.append(e)
                    self.mostrar(e)
        except KeyboardInterrupt:
            error = KeyboardInterrupt()
        except Exception as e:      # error del firmware o del puerto serie: se guarda lo que haya
            error = e
        b = calcular_bloque(eventos)
        fila.update(fin=datetime.now().strftime("%H:%M:%S"), enviados=b.enviados, pong_ok=b.pong_ok,
                    cierre="OK" if b.cierre else "FALLO",
                    ganancia_n2="" if b.boosted_n2 is None else "Boosted" if b.boosted_n2 else "NO comprobada")
        if b.totales:
            fila.update(b.totales)
        if b.arranques:
            fila["arranques"] = b.arranques[-1]
        if error is None:
            fila["validez"], fila["detalle"] = validez(b, self.arranque)
        else:
            fila["detalle"] = "interrumpido por el usuario" if isinstance(error, KeyboardInterrupt) else str(error)
        if b.arranques:
            self.arranque = b.arranques[-1]
        self.senal[bid] = self.medias(b)
        self.s.bloques.append(fila)
        self.s.guardar()            # tras CADA bloque
        self.resumir(b, fila)
        self.avisar_senal(fila)
        if isinstance(error, KeyboardInterrupt):
            raise error
        if error is not None:
            raise Interrumpida(str(error))
        return fila

    @staticmethod
    def mostrar(e: dict) -> None:
        if (e["dir"], e["tipo"], e["res"]) == ("RX", "PONG", "OK"):
            partes = []
            for s, pre in (("ida", "rem_"), ("vuelta", "")):
                rs, sn, sg = e[pre + "rssi_pkt"], e[pre + "snr"], e[pre + "sig_rssi"]
                partes.append(f"{SENTIDOS[s]} SignalRssi {sg:6.1f} SNR {sn:6.2f} "
                              f"(RssiPkt {rs:6.1f}, P contraste {potencia_senal(rs, sn):6.1f})")
            print(f"  {e['seq']:>3}  " + "  |  ".join(partes))
        elif e["dir"] == "RX" and e["tipo"] == "RESUMEN":
            print(f"  cierre {e['seq'] + 1}: {'respondido' if e['res'] == 'OK' else e['res']}")
        elif e["res"] != "OK":
            print(f"  {'-' if e['seq'] is None else e['seq']:>3}  {e['dir']} {e['tipo']}: {e['res']}")

    @staticmethod
    def resumir(b: Bloque, fila: dict) -> None:
        print(f"  => {fila['validez']}{': ' + fila['detalle'] if fila['detalle'] else ''}")
        if fila["validez"] != "OK":
            return
        print(f"     PER ida (N1>N2):    {b.ida.texto()}")
        print(f"     PER vuelta (N2>N1): {b.vuelta.texto()}")
        if b.enviados:
            print(f"     PER ida y vuelta:   {pct(1 - b.pong_ok / b.enviados)} ({b.enviados - b.pong_ok}/{b.enviados})")
        for s, nombre in SENTIDOS.items():
            r = resumen_senal(b.medidas[s])
            if r:
                print(f"     {nombre}: " + "; ".join(f"{k} {m:.1f} (mín {x:.1f})" for k, (m, x) in r.items()))
        for a in b.avisos:
            print(f"     AVISO: {a}")
        if b.pong_ok == 0 and not b.cierre:
            print("     Sin ninguna respuesta. Desde aquí no se distingue entre falta de alcance, SF distinto en N2 (mirar la\n"
                  "     OLED) y N2 apagada o reiniciándose.")

    def lanzar_valido(self, *a, **k) -> dict | None:
        """Repite un bloque no válido si el usuario quiere. None si prefiere no repetirlo."""
        while True:
            fila = self.lanzar(*a, **k)
            if fila["validez"] == "OK":
                return fila
            if preguntar("Bloque no válido: no contará en los resultados. ¿Repetirlo?", "sn", "s") == "n":
                return None

    # --- Recorrido ---
    def comprobar(self, sf: int, recorrido: str) -> bool:
        """5 intercambios junto a N2. False si el usuario decide no seguir con este SF."""
        print(f"\n--- Comprobación junto a N2: su OLED tiene que mostrar SF{sf} (PRG 2 s para cambiarlo) ---")
        nuevo = not any(p["recorrido"] == recorrido and int(p["sf"]) == sf for p in self.s.puntos)
        while preguntar("¿Estás junto a N2? (n = saltar la comprobación)", "sn", "s") == "n":
            if nuevo:
                print(f"  AVISO: el recorrido es nuevo y te saltas la comprobación del SF. Si N2 no está en SF{sf}, lejos de ella\n"
                      "  parecerá falta de alcance.")
                if preguntar("  ¿Saltarla de todas formas?", "sn", "n") == "n":
                    continue
            self.arranque = self.s.ultimo_arranque()
            return True
        while True:
            input("Pulsa Intro para empezar.")
            self.arranque = None        # se toma el que diga N2
            fila = self.lanzar(sf, POT_BASE, N_COMPROBACION, "comprobacion", recorrido=recorrido)
            if fila["pong_ok"] and fila["validez"] == "OK":
                print(f"  N2 responde: arranques = {self.arranque}, ganancia: {fila['ganancia_n2']}.")
                return True
            print(f"\nAVISO: N2 no ha respondido bien. Los SF PUEDEN NO COINCIDIR: mira que la OLED de N2 muestre SF{sf}.\n"
                  "Si acabas de encenderla o de cambiar el SF, espera 10 s: el duty cycle retrasa su primera respuesta.")
            r = preguntar("r = repetir, c = continuar igualmente, x = dejar este recorrido", "rcx", "r")
            if r != "r":
                return r == "c"

    def pedir_punto(self, recorrido: str, sf: int) -> dict:
        numero = 1 + max((int(p["punto"]) for p in self.s.puntos), default=0)
        print(f"\n--- Punto {numero} (recorrido {recorrido}, SF{sf}) ---")
        anteriores = [p for p in self.s.puntos if p["recorrido"] == recorrido]
        while True:
            gps = None
            if preguntar("Distancia: m = en metros, g = con GPS", "mg", "m") == "m":
                d, origen = preguntar_numero("Distancia N1-N2 en metros", 0.1, 50000), "medida"
            else:
                if self.gps_n2 is None:
                    self.gps_n2 = preguntar_coordenadas("Posición de N2")
                gps = preguntar_coordenadas("Posición de N1")
                d, origen = round(distancia_gps(*gps, *self.gps_n2), 1), "gps"
                print(f"  Distancia calculada: {metros(d)}. "
                      + ("Las coordenadas SE GUARDARÁN." if self.s.con_coordenadas else "Las coordenadas no se guardan."))
            no_menores = [p for p in anteriores if d <= float(p["distancia_m"])]
            for p in no_menores:
                igual = d == float(p["distancia_m"])
                print(f"  AVISO: es {'IGUAL que' if igual else 'MENOR que'} la del punto {p['punto']} "
                      f"({metros(float(p['distancia_m']))})." + (" El análisis sumará los dos puntos." if igual else ""))
            # Con aviso no hay respuesta por defecto: un Intro no basta para aceptarla
            if preguntar(f"Punto {numero} a {str(d).replace('.', ',')} m, ¿correcto?", "sn", "" if no_menores else "s") == "s":
                break
            if gps:
                self.gps_n2 = None      # el error puede estar en cualquiera de las dos posiciones
        h1 = preguntar_numero("Altura de la antena de N1 (m)", 0, 200)
        if self.h_n2 is None:
            self.h_n2 = preguntar_numero("Altura de la antena de N2 (m)", 0, 200)
        notas = input("Notas (sin datos de ubicación: el repositorio es público): ").strip()
        fila = {"punto": str(numero), "recorrido": recorrido, "sf": sf, "distancia_m": d, "origen": origen, "h_n1_m": h1,
                "h_n2_m": self.h_n2, "hora": datetime.now().strftime("%H:%M:%S"), "notas": notas}
        self.s.puntos.append(fila)
        if gps and self.s.con_coordenadas:
            self.s.coord.append(dict(zip(COL_COORD, (str(numero), *gps, *self.gps_n2))))
        self.s.guardar()
        return fila

    def medir_punto(self, p: dict) -> None:
        sf, k = int(p["sf"]), {"punto": p["punto"], "recorrido": p["recorrido"]}
        n = self.args.n or N_DEFECTO[sf]
        hechos = {int(b["rep"]) for b in self.s.validos(p["punto"])}
        for rep in range(1, BLOQUES_POR_PUNTO + 1):
            if rep in hechos:
                continue
            input(f"\nPunto {p['punto']} ({metros(float(p['distancia_m']))}), bloque {rep} de {BLOQUES_POR_PUNTO}. "
                  f"{'Coloca' if rep == 1 else 'Mueve un poco'} N1 y pulsa Intro.")
            self.lanzar_valido(sf, POT_BASE, n, "principal", rep=rep, **k)
        if sf == 7 and not self.s.validos(p["punto"], "extra") and \
                preguntar(f"¿Bloque extra a {POT_EXTRA} dBm? (previsto a 100 m y en el punto más lejano)", "sn", "n") == "s":
            self.lanzar_valido(7, POT_EXTRA, N_EXTRA, "extra", **k)

    def dos_sin_pong(self, recorrido: str) -> bool:
        """¿Los dos últimos puntos del recorrido, a distancias distintas, tienen todos sus bloques con 0 PONG?"""
        ultimos: dict[float, int] = {}
        for p in reversed([p for p in self.s.puntos if p["recorrido"] == recorrido]):
            v = self.s.validos(p["punto"])
            d = float(p["distancia_m"])
            if not v or (d not in ultimos and len(ultimos) == 2):
                break
            ultimos[d] = ultimos.get(d, 0) + sum(int(b["pong_ok"]) for b in v)
        return len(ultimos) == 2 and not any(ultimos.values())

    def recorrido(self) -> None:
        sf = int(preguntar("\nSF del recorrido: 7 = SF7, 1 = SF10", "71", "7").replace("1", "10"))
        pendiente = next((p for p in reversed(self.s.puntos) if int(p["sf"]) == sf), None)
        if pendiente and len(self.s.validos(pendiente["punto"])) >= BLOQUES_POR_PUNTO:
            pendiente = None
        ultimo = max((int(p["recorrido"]) for p in self.s.puntos), default=0)
        del_sf = [p for p in self.s.puntos if int(p["sf"]) == sf]
        if del_sf and preguntar(f"Ya hay puntos con SF{sf}. ¿Seguir ese recorrido?", "sn", "s") == "s":
            nombre = del_sf[-1]["recorrido"]
        else:
            nombre, pendiente = str(ultimo + 1), None
        if not self.comprobar(sf, nombre):
            return
        while True:
            if pendiente:
                faltan = BLOQUES_POR_PUNTO - len(self.s.validos(pendiente["punto"]))
                r = preguntar(f"\nEl punto {pendiente['punto']} ({metros(float(pendiente['distancia_m']))}) no está completo "
                              f"(faltan {faltan}). ¿Completarlo?", "sn", "s")
                p, pendiente = (pendiente if r == "s" else None), None
            else:
                p = None
            self.medir_punto(p or self.pedir_punto(nombre, sf))
            defecto = "o"
            if self.dos_sin_pong(nombre):
                print("\nDos distancias seguidas con 0 PONG: PROPONGO TERMINAR este recorrido. Puedes seguir si quieres.")
                defecto = "t"
            if preguntar("o = otro punto, t = terminar el recorrido", "ot", defecto) == "t":
                return

    def referencia(self) -> None:
        d = self.args.distancia
        print(f"\nReferencia a {metros(d)} (mismo montaje que potencia_v1), n = {self.args.n or N_REFERENCIA}")
        anterior = None
        for i, (sf, pot) in enumerate(PLAN_REFERENCIA, 1):
            if any(b["uso"] == "referencia" and b["validez"] == "OK" and (int(b["sf"]), int(b["p_dbm"])) == (sf, pot)
                   for b in self.s.bloques):
                print(f"SF{sf} a {pot} dBm: ya medido, se salta.")
                continue
            if sf != anterior and not self.comprobar(sf, "1"):
                return
            anterior = sf
            punto = next((p for p in self.s.puntos if int(p["sf"]) == sf and float(p["distancia_m"]) == d), None)
            if punto is None:
                punto = {"punto": str(len(self.s.puntos) + 1), "recorrido": "1", "sf": sf, "distancia_m": d,
                         "origen": "medida", "h_n1_m": "", "h_n2_m": "", "hora": datetime.now().strftime("%H:%M:%S"),
                         "notas": "referencia"}
                self.s.puntos.append(punto)
            self.lanzar_valido(sf, pot, self.args.n or N_REFERENCIA, "referencia", punto=punto["punto"], recorrido="1", rep=i)


def conectar(serial, args, carpeta: Path) -> Placa:
    """Busca N1 por su MAC (nunca por el COM) y abre su log."""
    if args.puerto:
        puertos = [args.puerto]
    else:
        from serial.tools.list_ports import comports
        puertos = [p.device for p in comports() if p.vid == VID_SILABS]
    mac_n1 = next(m for m, n in PLACAS.items() if n == "N1")
    for puerto in puertos:
        mac = preguntar_mac(serial, puerto)
        print(f"  {puerto}: {mac or 'sin respuesta'}{' -> ' + PLACAS[mac] if mac in PLACAS else ''}")
        if mac == mac_n1:
            marca = datetime.now().strftime("%y%m%d-%H%M%S")
            return PlacaN1(serial, "N1", mac, puerto, carpeta / f"alcance-N1-{marca}.log")
    raise ErrorEntrada(f"no se ha encontrado N1 ({mac_n1}) en: {', '.join(puertos) or 'ningún puerto'}")


def medir(args, serial=None) -> int:
    serial = serial or importar_serial()
    hoy = f"{datetime.now():%Y-%m-%d}"
    carpeta = Path(args.salida or f"data/{hoy}_{'referencia_v2' if args.referencia else 'alcance_v1'}")
    titulo = "Referencia de enlace_v2 a corta distancia" if args.referencia else "Alcance en campo abierto (enlace_v2)"
    if args.con_coordenadas:
        print("AVISO: --con-coordenadas guarda la posición en coordenadas.csv, y el repositorio es PÚBLICO.")
        if preguntar("¿Guardarlas de verdad?", "sn", "n") == "n":
            args.con_coordenadas = False
    sesion = Sesion(carpeta, titulo, args.con_coordenadas)
    if sesion.bloques:
        print(f"Se reanuda {carpeta}: {len(sesion.puntos)} puntos y {len(sesion.bloques)} bloques guardados.")
    n1 = conectar(serial, args, carpeta)
    try:
        ident = orden(n1, "ID?", "#ID,", "ERR,")
        if "fw=enlace_v2,rol=iniciador" not in ident:
            raise ErrorEntrada(f"N1 no lleva el iniciador de enlace_v2: {ident}")
        estado = orden(n1, "STATUS?", "#STATUS,", "ERR,")
        if "radio=OK" not in estado or f"rxgain={RXGAIN_BOOSTED}" not in estado:
            raise ErrorEntrada(f"la radio de N1 no está lista o no está en Rx Boosted: {estado}")
        sesion.ganancia_n1 = f"Boosted (registro 0x08AC = {RXGAIN_BOOSTED})"
        print(f"N1 en {n1.puerto}: enlace_v2 iniciador, Rx Boosted comprobado.")
        if input("¿Antenas conectadas en las DOS placas? Escribe 'si' para empezar: ").strip().lower() != "si":
            print("Cancelado: no se ha transmitido nada.")
            return 1
        m = Medidor(sesion, n1, args)
        if args.referencia:
            m.referencia()
        else:
            while True:
                m.recorrido()
                if preguntar("\n¿Otro recorrido (otro SF)?", "sn", "n") == "n":
                    break
        return 0
    except (KeyboardInterrupt, EOFError):
        print("\nInterrumpido. Lo medido está guardado; al relanzar el script el mismo día se continúa.")
        return 2
    except (Interrumpida, RuntimeError) as e:
        print(f"\nMEDIDA INTERRUMPIDA: {e}\nLo medido está guardado; revisa N1 y relanza el script para continuar.")
        return 2
    finally:
        try:
            n1.enviar("STOP")
            n1.esperar(("OK,STOP",), 1.0)
        except Exception:
            pass
        n1.cerrar()
        if sesion.bloques or sesion.puntos:
            sesion.guardar()        # con el log ya cerrado: SHA-256 definitivo
            print(f"Datos en {carpeta}")
        elif not any(carpeta.glob("*.csv")):
            print(f"No se ha medido ningún bloque; queda el log en {carpeta}")


# === Análisis ========================================================================================

def leer_eventos(carpeta: Path) -> dict[int, list[dict]]:
    """Eventos EV del iniciador por bloque, de todos los logs de la sesión (el identificador no se repite)."""
    por_bloque: dict[int, list[dict]] = {}
    for ruta in sorted(carpeta.glob("alcance-N1-*.log")):
        for cruda in ruta.read_text(encoding="ascii", errors="replace").splitlines():
            m = RE_LINEA.match(cruda)
            e = leer_ev(m[1]) if m else None
            if e and e["rol"] == "I" and e["bloque"] is not None:
                por_bloque.setdefault(e["bloque"], []).append(e)
    return por_bloque


def num(x: float | None, dec: int = 4) -> str:
    return "" if x is None else f"{x:.{dec}f}"


def analizar(carpeta: Path, salida: Path | None) -> int:
    if not (carpeta / "bloques.csv").is_file():
        raise ErrorEntrada(f"{carpeta} no tiene bloques.csv")
    if salida and carpeta.resolve() in salida.resolve().parents:
        raise ErrorEntrada("--out no puede estar en la carpeta de la sesión: data/ es solo para datos en bruto")
    puntos = {p["punto"]: p for p in leer_csv(carpeta / "puntos.csv")}
    eventos = leer_eventos(carpeta)
    descuadres, grupos, paquetes = [], {}, []
    for f in leer_csv(carpeta / "bloques.csv"):
        if f["uso"] == "comprobacion":
            continue
        if f["validez"] != "OK":
            print(f"Excluido el bloque {f['bloque']} (punto {f['punto']}): {f['validez']}: {f['detalle']}")
            continue
        b = calcular_bloque(eventos.get(int(f["bloque"]), []))
        t = b.totales or {}
        for col, v in (("enviados", b.enviados), ("pong_ok", b.pong_ok), ("ping_rx", t.get("ping_rx", "")),
                       ("pong_duty", t.get("pong_duty", "")), ("pong_err", t.get("pong_err", ""))):
            if f[col] != str(v):
                descuadres.append(f"bloque {f['bloque']}: {col} = {f[col] or '-'} en bloques.csv y {v} en el log")
        if mal := next((a for a in b.avisos if a.startswith("DESCUADRE")), None):   # cuentas imposibles: fuera
            descuadres.append(f"bloque {f['bloque']}, excluido: {mal.removeprefix('DESCUADRE: ')}")
            continue
        d = float(puntos[f["punto"]]["distancia_m"])
        for s in SENTIDOS:
            clave = (f["uso"], int(f["sf"]), int(f["p_dbm"]), d, s)
            g = grupos.setdefault(clave, {"cuenta": Cuenta(), "n": 0, "med": [], "por_bloque": []})
            c = b.ida if s == "ida" else b.vuelta
            g["cuenta"] += c
            g["n"] += 1
            g["med"] += b.medidas[s]
            g["por_bloque"].append("/".join(num(x, 3) or "-" for x in dict.fromkeys(c.per())))
            for seq, rs, sn, sg in b.medidas[s]:
                paquetes.append([f["bloque"], f["uso"], f["punto"], f"{d:g}", f["sf"], f["p_dbm"], SENTIDOS[s], seq,
                                 f"{sg:.1f}", f"{sn:.2f}", f"{rs:.1f}", f"{potencia_senal(rs, sn):.2f}"])

    cab = ["Uso", "SF", "P configurada (dBm)", "Distancia (m)", "Sentido", "Bloques válidos", "Emitidos mín", "Emitidos máx",
           "Recibidos mín", "Recibidos máx", "PER mín", "PER máx", "Wilson inf 95%", "Wilson sup 95%", "PER por bloque"]
    cab += [f"{m} {x} ({'dB' if m == 'SNR' else 'dBm'})" for m in ("SignalRssiPkt", "SNR", "RssiPkt", "P contraste")
            for x in ("medio", "mín")]
    tabla = []
    print()
    for (uso, sf, pot, d, s), g in sorted(grupos.items()):
        c: Cuenta = g["cuenta"]
        a, z = c.per()
        w = wilson(*c.mejor) if c.exacta else (None, None)
        r = resumen_senal(g["med"])
        senal = [num(x, 2) for m in ("SignalRssiPkt", "SNR", "RssiPkt", "P contraste") for x in r.get(m, (None, None))]
        tabla.append([uso, sf, pot, f"{d:g}", SENTIDOS[s], g["n"], c.emitidos_min, c.emitidos_max, c.recibidos_min,
                      c.recibidos_max, num(a), num(z), num(w[0]), num(w[1]), " ".join(g["por_bloque"]), *senal])
        print(f"{uso:<10} SF{sf:<2} {pot:>3} dBm {metros(d):>9} {SENTIDOS[s]}: PER {c.texto()}"
              + (f"; SignalRssiPkt medio {r['SignalRssiPkt'][0]:.1f} dBm" if r else ""))

    alcances = []
    for sf in sorted({k[1] for k in grupos if k[0] == "principal"}):
        for s in SENTIDOS:
            por_d = {d: (g["cuenta"], g["n"]) for (uso, f, _p, d, t), g in grupos.items()
                     if (uso, f, t) == ("principal", sf, s)}
            al = calcular_alcance(por_d)
            print(f"\nALCANCE SF{sf} {SENTIDOS[s]} a {POT_BASE} dBm configurados (PER <= {PER_MAX_PCT} %): {al.texto}")
            if al.distancia_m is not None:
                print(f"  PER a esa distancia: {por_d[al.distancia_m][0].texto()}")
            for x in al.avisos:
                print(f"  AVISO: {x}")
            alcances.append([sf, SENTIDOS[s], POT_BASE, al.texto, num(al.distancia_m, 1), " | ".join(al.avisos)])
    comparar_v1(grupos)

    if salida:
        salida.parent.mkdir(parents=True, exist_ok=True)
        cab_paq = ["Bloque", "Uso", "Punto", "Distancia (m)", "SF", "P configurada (dBm)", "Sentido", "Seq",
                   "SignalRssiPkt (dBm)", "SNR (dB)", "RssiPkt (dBm)", "P contraste (dBm)"]
        cab_alc = ["SF", "Sentido", "P configurada (dBm)", "Alcance", "Distancia (m)", "Avisos"]
        for sufijo, c, filas in (("", cab, tabla), ("_paquetes", cab_paq, paquetes), ("_alcance", cab_alc, alcances)):
            if not filas:
                continue
            ruta = salida.with_name(salida.stem + sufijo + ".csv")
            with ruta.open("w", newline="", encoding="utf-8-sig") as fich:
                csv.writer(fich, delimiter=";", lineterminator="\n").writerows([c, *filas])
            print(f"\nEscrito {ruta}", end="")
        print()
    for x in descuadres:
        print(f"DESCUADRE: {x}")
    return 2 if descuadres else 0


def comparar_v1(grupos: dict) -> None:
    """Referencia frente a potencia_v1: SF7 a 0 y 13 dBm. Se compara SignalRssiPkt, que es lo que registró v1."""
    filas = {(pot, SENTIDOS[s]): g for (uso, sf, pot, _d, s), g in sorted(grupos.items())
             if uso == "referencia" and sf == 7 and g["med"]}
    if not filas or not TABLA_V1.is_file():
        return
    with TABLA_V1.open(newline="", encoding="utf-8-sig") as f:
        v1 = list(csv.DictReader(f, delimiter=";"))
    print(f"\nComparación con {TABLA_V1} (SignalRssiPkt medio; cambian el firmware y la ganancia de recepción):")
    for (pot, sent), g in filas.items():
        antes = [r for r in v1 if int(r["P (dBm)"]) == pot and r["Sentido"] == sent]
        if antes:
            a = statistics.fmean(float(r["RSSI medio (dBm)"]) for r in antes)
            sa = statistics.fmean(float(r["SNR medio (dB)"]) for r in antes)
            r = resumen_senal(g["med"])
            h, sh = r["SignalRssiPkt"][0], r["SNR"][0]
            print(f"  {pot:>3} dBm {sent}: v1 {a:.2f} dBm, v2 {h:.2f} dBm, diferencia {h - a:+.2f} dB; "
                  f"SNR v1 {sa:.2f}, v2 {sh:.2f} dB")


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Medida de alcance con firmware/enlace_v2.")
    ap.add_argument("--n", type=int, help="PING por bloque (por defecto 25 en SF7, 15 en SF10 y 30 en la referencia)")
    ap.add_argument("--puerto", help="puerto de N1 (por defecto se busca entre los CP210x); siempre se comprueba la MAC")
    ap.add_argument("--salida", help="carpeta de la sesión")
    ap.add_argument("--con-coordenadas", action="store_true", help="guardar las coordenadas GPS (el repositorio es público)")
    ap.add_argument("--referencia", action="store_true", help="referencia a 2,04 m: SF7 a -9, 0 y 13 dBm y SF10 a -9 dBm")
    ap.add_argument("--distancia", type=float, default=D_REFERENCIA_M, help="distancia de la referencia en metros")
    ap.add_argument("--analizar", type=Path, metavar="CARPETA", help="analizar una sesión guardada (no abre puertos)")
    ap.add_argument("--out", type=Path, help="CSV de salida del análisis")
    args = ap.parse_args(argv)
    try:
        if args.n is not None and not 1 <= args.n <= 1000:
            raise ErrorEntrada("--n debe estar en [1, 1000]")
        if args.analizar:
            return analizar(args.analizar, args.out)
        return medir(args)
    except ErrorEntrada as e:
        print(f"ERROR: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
