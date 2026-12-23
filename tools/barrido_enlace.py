#!/usr/bin/env python3
"""Barrido de parámetros del enlace LoRa con firmware/enlace_v1 (D-FW1..3, 2026-12-06).

Uso:
    python tools/barrido_enlace.py --solo-estimar [--plan tools/planes/barrido_v1.csv]
    python tools/barrido_enlace.py --iniciador N1 --respondedor N2 [--plan ...] [--salida data/AAAA-MM-DD_barrido_v1]

Qué hace:
  - Lee el plan (CSV; las líneas que empiezan por # se ignoran) y lo valida con la MISMA lista blanca
    que el firmware (config_enlace.h). El firmware vuelve a validarlo: esta es solo la primera barrera.
  - Calcula el ToA de cada punto con una réplica de RadioLib 7.8.1 (SX126x::calculateTimeOnAir,
    SX126x.cpp:739-770, y el LDRO automático de SX126x_commands.cpp:222-228) y estima la duración.
  - --solo-estimar: termina ahí (no abre ningún puerto; no necesita pyserial).
  - Si no, identifica las placas por la MAC que devuelven a "ID?" (nunca por el COM: las 4 placas
    comparten SER=0001 en el CP2102), pide confirmar que las antenas están puestas, y por cada punto
    manda CFG (primero al respondedor), comprueba que el ToA del firmware coincide con el calculado,
    manda START (primero al respondedor), espera END del iniciador y manda STOP a las dos.
  - Entre los dos START espera a que el limitador de duty cycle del respondedor le deje transmitir (línea
    "#DUTY primera TX permitida dentro de X ms"). Su último PONG es posterior al último PING, así que queda
    libre más tarde que el iniciador: sin esta espera, los primeros PONG de un punto podían salir como DUTY.
  - Guarda los logs EN BRUTO de cada placa (cada línea con la hora del PC "HH:MM:SS.mmm > ", como el
    monitor de PlatformIO) en data/AAAA-MM-DD_barrido_v1/, más sesion.csv, una copia del plan con su
    SHA-256 y un README.md según la convención de data/ (CLAUDE.md). El análisis va aparte (analysis/).

Códigos de salida: 0 = correcto; 1 = error en las entradas o en el entorno; 2 = algún punto falló.
Requiere Python 3.12 y, salvo con --solo-estimar, pyserial (tools/requirements.txt).
"""
from __future__ import annotations

import argparse
import csv
import hashlib
import io
import queue
import re
import shutil
import sys
import threading
import time
from dataclasses import dataclass
from datetime import datetime
from pathlib import Path

# PLACAS (MAC -> N1..N4) se importa de analiza_fase_b.py, que no se modifica (generó resultados
# versionados). Comprobado: su código principal está bajo if __name__ == "__main__" (líneas 552-553) y a
# nivel de módulo solo hay imports, constantes y definiciones, así que importarlo no ejecuta nada.
sys.dont_write_bytecode = True      # que importar no deje tools/__pycache__/
sys.path.insert(0, str(Path(__file__).resolve().parent))
from analiza_fase_b import PLACAS  # noqa: E402

# --- Límites: los mismos que firmware/enlace_v1/src/config_enlace.h ---------------------------------
# (f_kHz, BW_kHz) -> índice de sub-banda. 868300/500 QUITADO: pendiente de verificar en ERC/REC 70-03.
LISTA_BLANCA = {(869525, 125): 1, (868100, 125): 0, (868300, 125): 0, (868500, 125): 0, (868300, 250): 0}
SUBBANDAS = {0: ("868.0-868.6", 120), 1: ("869.40-869.65", 12)}   # nombre, factor del periodo mínimo
POT_MIN_DBM, POT_MAX_DBM = -9, 13
SF_MIN, SF_MAX = 7, 12
CR_MIN, CR_MAX = 5, 8
CABECERA_B, LEN_MAX = 7, 255
N_MAX = 65535
PREAMBULO = 8
MARGEN_CICLO_MS = 100      # = MARGEN_CICLO_MS del firmware
GUARDA_MS = 20             # decisión P1 (c)
SEG_POR_PUNTO = 3.0        # CFG + START + STOP + margen, estimado
T_DUTY = "#DUTY primera TX permitida"      # main.cpp:611; solo sale si la placa aún no puede transmitir
RE_DUTY = re.compile(r"^#DUTY primera TX permitida dentro de (\d+) ms$")
PLAZO_DUTY_S = 0.5         # si la línea no llega en este plazo, no hay que esperar
MARGEN_DUTY_MS = 50        # margen sobre la espera que indica el respondedor
COLUMNAS = ["id", "f_khz", "bw_khz", "sf", "cr", "pot_dbm", "len_b", "n", "nota"]
BAUDIOS = 115200
VID_SILABS = 0x10C4        # CP210x (Silicon Labs). PID esperado 0xEA60: SIN VERIFICAR en estas placas.


class ErrorEntrada(Exception):
    """Error en el plan, en los argumentos o en el entorno: código de salida 1."""


# --- ToA (réplica de RadioLib 7.8.1) -------------------------------------------------------------

def ldro_auto(sf: int, bw_khz: int) -> bool:
    """LDRO que pone RadioLib en automático: T_sym = 2^SF / BW >= 16 ms (SX126x_commands.cpp:222-228)."""
    return (2 ** sf) / bw_khz >= 16.0


def toa_us(sf: int, bw_khz: int, cr: int, length: int, pre: int = PREAMBULO, crc: bool = True,
           implicito: bool = False) -> int:
    """SX126x::calculateTimeOnAir (SX126x.cpp:739-770), en µs y con la misma aritmética entera."""
    sym_us = int((1000 * 10 << sf) / (bw_khz * 10))
    c1x4, c2 = (25, 0) if sf in (5, 6) else (17, 8)
    div = 4 * (sf - 2) if ldro_auto(sf, bw_khz) else 4 * sf
    bits = max(8 * length + (16 if crc else 0) - 4 * sf + c2 + (0 if implicito else 20), 0)
    n_pre = (bits + div - 1) // div
    n_sym_x4 = (pre + 8) * 4 + c1x4 + n_pre * cr * 4
    return (sym_us * n_sym_x4) // 4


# --- Plan --------------------------------------------------------------------------------------

@dataclass
class Punto:
    id: int
    f_khz: int
    bw_khz: int
    sf: int
    cr: int
    pot_dbm: int
    len_b: int
    n: int
    nota: str

    @property
    def subbanda(self) -> int:
        return LISTA_BLANCA[(self.f_khz, self.bw_khz)]

    @property
    def factor(self) -> int:
        return SUBBANDAS[self.subbanda][1]

    @property
    def toa(self) -> int:
        return toa_us(self.sf, self.bw_khz, self.cr, self.len_b)

    def ciclo_s(self, guarda_ms: int, gap_ms: int) -> float:
        """Separación entre PINGs: max(factor x ToA + margen, intercambio + gap), como el firmware."""
        duty = (self.factor * self.toa) / 1e6 + MARGEN_CICLO_MS / 1000
        intercambio = (2 * self.toa) / 1e6 + guarda_ms / 1000 + 0.010
        return max(duty, intercambio + gap_ms / 1000)

    def linea_cfg(self, rol: str, guarda_ms: int, gap_ms: int) -> str:
        return (f"CFG,{self.id},{rol},{self.f_khz},{self.bw_khz},{self.sf},{self.cr},{self.pot_dbm},"
                f"{self.len_b},{self.n},{gap_ms},{guarda_ms}")


def leer_plan(ruta: Path) -> list[Punto]:
    if not ruta.is_file():
        raise ErrorEntrada(f"no existe el plan {ruta}")
    texto = ruta.read_text(encoding="utf-8-sig")
    utiles = [l for l in texto.splitlines() if l.strip() and not l.lstrip().startswith("#")]
    lector = csv.DictReader(io.StringIO("\n".join(utiles)))
    if [c.strip() for c in (lector.fieldnames or [])] != COLUMNAS:
        raise ErrorEntrada(f"{ruta.name}: las columnas deben ser {','.join(COLUMNAS)}")
    puntos, ids = [], set()
    for fila in lector:
        try:
            p = Punto(*(int(fila[c]) for c in COLUMNAS[:-1]), nota=(fila["nota"] or "").strip())
        except (TypeError, ValueError):
            raise ErrorEntrada(f"{ruta.name}: fila con campos no enteros: {fila}") from None
        errores = []
        if not 0 <= p.id <= 255 or p.id in ids:
            errores.append("id fuera de [0, 255] o repetido")
        if (p.f_khz, p.bw_khz) not in LISTA_BLANCA:
            errores.append(f"par f={p.f_khz} kHz BW={p.bw_khz} kHz fuera de la lista blanca")
        if not POT_MIN_DBM <= p.pot_dbm <= POT_MAX_DBM:
            errores.append(f"potencia {p.pot_dbm} dBm fuera de [{POT_MIN_DBM}, {POT_MAX_DBM}]")
        if not SF_MIN <= p.sf <= SF_MAX:
            errores.append(f"SF{p.sf} fuera de [{SF_MIN}, {SF_MAX}]")
        if not CR_MIN <= p.cr <= CR_MAX:
            errores.append(f"CR 4/{p.cr} fuera de [4/{CR_MIN}, 4/{CR_MAX}]")
        if not CABECERA_B <= p.len_b <= LEN_MAX:
            errores.append(f"L={p.len_b} B fuera de [{CABECERA_B}, {LEN_MAX}]")
        if not 1 <= p.n <= N_MAX:
            errores.append(f"N={p.n} fuera de [1, {N_MAX}]")
        if errores:
            raise ErrorEntrada(f"{ruta.name}: punto {fila.get('id')}: " + "; ".join(errores))
        ids.add(p.id)
        puntos.append(p)
    if not puntos:
        raise ErrorEntrada(f"{ruta.name}: no tiene ningún punto")
    return puntos


def espera_duty_s(p: Punto, anterior: Punto | None, guarda_ms: int) -> float:
    """Espera estimada entre los dos START, aparte de los n ciclos del punto anterior (que ya incluyen su periodo).

    En la misma sub-banda, el último PONG empieza un ToA y la guarda después del último PING. Si no, se cuenta el
    plazo de la línea #DUTY. No incluye la espera por transmisiones anteriores a la sesión: no se conocen.
    """
    if anterior is None or anterior.subbanda != p.subbanda:
        return PLAZO_DUTY_S
    return max(0.0, anterior.toa / 1e6 + (guarda_ms + MARGEN_DUTY_MS - MARGEN_CICLO_MS) / 1000)


def estimar(puntos: list[Punto], guarda_ms: int, gap_ms: int) -> float:
    print(f"{'id':>3} {'f (kHz)':>8} {'BW':>4} {'SF':>3} {'CR':>4} {'P':>4} {'L':>4} {'N':>3} {'LDRO':>4} "
          f"{'ToA (ms)':>9} {'factor':>6} {'ciclo (s)':>9} {'punto (min)':>11}  nota")
    total = esperas = 0.0
    for anterior, p in zip([None, *puntos], puntos):
        espera = espera_duty_s(p, anterior, guarda_ms)
        dur = espera + p.n * p.ciclo_s(guarda_ms, gap_ms) + SEG_POR_PUNTO
        esperas += espera
        total += dur
        print(f"{p.id:>3} {p.f_khz:>8} {p.bw_khz:>4} {p.sf:>3} {'4/' + str(p.cr):>4} {p.pot_dbm:>4} {p.len_b:>4} "
              f"{p.n:>3} {'on' if ldro_auto(p.sf, p.bw_khz) else 'off':>4} {p.toa / 1000:>9.3f} {p.factor:>6} "
              f"{p.ciclo_s(guarda_ms, gap_ms):>9.2f} {dur / 60:>11.2f}  {p.nota}")
    radio = sum(p.n * p.ciclo_s(guarda_ms, gap_ms) for p in puntos)
    print(f"\nPuntos: {len(puntos)}; intercambios: {sum(p.n for p in puntos)}; guarda {guarda_ms} ms; gap {gap_ms} ms")
    print(f"Duración estimada: {radio / 60:.1f} min de radio + {esperas / 60:.1f} min de esperas del "
          f"respondedor + {len(puntos) * SEG_POR_PUNTO / 60:.1f} min de órdenes = {total / 60:.1f} min")
    return total


# --- Serie -------------------------------------------------------------------------------------

def importar_serial():
    try:
        import serial  # noqa: F401
        import serial.tools.list_ports  # noqa: F401
    except ImportError:
        raise ErrorEntrada("falta pyserial: python -m pip install --user -r tools/requirements.txt") from None
    return serial


def abrir_puerto(serial, puerto: str):
    s = serial.Serial()
    s.port = puerto
    s.baudrate = BAUDIOS
    s.timeout = 0.1
    s.dtr = False      # que abrir el puerto no reinicie el ESP32 (circuito de la V3.4 SIN VERIFICAR)
    s.rts = False
    s.open()
    return s


def preguntar_mac(serial, puerto: str, espera_s: float = 4.0) -> str | None:
    """Abre el puerto, manda ID? y devuelve la MAC (de '#ID,mac=' o de 'EFUSE MAC:' si la placa arranca)."""
    try:
        s = abrir_puerto(serial, puerto)
    except serial.SerialException:
        return None
    try:
        s.reset_input_buffer()
        fin = time.monotonic() + espera_s
        siguiente_id = 0.0
        while time.monotonic() < fin:
            if time.monotonic() >= siguiente_id:
                s.write(b"ID?\n")
                siguiente_id = time.monotonic() + 1.0
            linea = s.readline().decode("ascii", errors="replace").strip()
            if linea.startswith("#ID,"):
                campos = dict(c.split("=", 1) for c in linea[4:].split(",") if "=" in c)
                return campos.get("mac")
            if linea.startswith("EFUSE MAC: "):
                return linea[len("EFUSE MAC: "):].strip()
        return None
    finally:
        s.close()


class Placa:
    """Una placa abierta: un hilo guarda cada línea en bruto (con la hora del PC) y la deja en una cola."""

    def __init__(self, serial, nombre: str, mac: str, puerto: str, ruta_log: Path):
        self.nombre, self.mac, self.puerto, self.ruta_log = nombre, mac, puerto, ruta_log
        self.s = abrir_puerto(serial, puerto)
        self.log = ruta_log.open("ab")
        self.cola: queue.Queue[str] = queue.Queue()
        self.reinicio = threading.Event()
        self._parar = threading.Event()
        self._hilo = threading.Thread(target=self._leer, daemon=True)
        self._hilo.start()

    def _leer(self) -> None:
        while not self._parar.is_set():
            try:
                cruda = self.s.readline()
            except Exception:  # puerto desconectado
                self.reinicio.set()
                return
            if not cruda:
                continue
            ahora = datetime.now()
            self.log.write(f"{ahora:%H:%M:%S}.{ahora.microsecond // 1000:03d} > ".encode("ascii") + cruda)
            if not cruda.endswith(b"\n"):
                self.log.write(b"\n")
            self.log.flush()
            texto = cruda.decode("ascii", errors="replace").strip()
            if texto.startswith("EFUSE MAC:"):
                self.reinicio.set()
            self.cola.put(texto)

    def enviar(self, linea: str) -> None:
        self.s.write((linea + "\n").encode("ascii"))

    def esperar(self, prefijos: tuple[str, ...], timeout_s: float) -> str | None:
        fin = time.monotonic() + timeout_s
        while time.monotonic() < fin:
            try:
                linea = self.cola.get(timeout=0.2)
            except queue.Empty:
                continue
            if linea.startswith(prefijos):
                return linea
        return None

    def vaciar(self) -> None:
        while not self.cola.empty():
            self.cola.get_nowait()

    def cerrar(self) -> None:
        self._parar.set()
        self._hilo.join(timeout=1.0)
        self.s.close()
        self.log.close()


def orden(placa: Placa, linea: str, ok: str, err: str, timeout_s: float = 3.0) -> str:
    placa.enviar(linea)
    r = placa.esperar((ok, err), timeout_s)
    if r is None:
        raise RuntimeError(f"{placa.nombre}: sin respuesta a '{linea}'")
    if r.startswith(err):
        raise RuntimeError(f"{placa.nombre}: {r}")
    return r


def ejecutar_punto(p: Punto, ini: Placa, resp: Placa, guarda_ms: int, gap_ms: int) -> dict:
    fila = {"id": p.id, "nota": p.nota, "inicio": datetime.now().strftime("%H:%M:%S"), "fin": "",
            "resultado": "", "enviados": "", "pong_ok": "", "detalle": ""}
    for pl in (ini, resp):
        pl.vaciar()
        pl.reinicio.clear()
    try:
        for pl, rol in ((resp, "R"), (ini, "I")):
            r = orden(pl, p.linea_cfg(rol, guarda_ms, gap_ms), f"OK,CFG,{p.id},", "ERR,CFG")
            campos = dict(c.split("=", 1) for c in r.split(",") if "=" in c)
            if int(campos.get("toa_us", -1)) != p.toa:
                raise RuntimeError(f"{pl.nombre}: ToA del firmware {campos.get('toa_us')} us != calculado {p.toa} us")
        orden(resp, "START", f"OK,START,{p.id}", "ERR,START")
        linea = resp.esperar((T_DUTY,), PLAZO_DUTY_S)
        if linea:
            m = RE_DUTY.match(linea)
            if not m:
                raise RuntimeError(f"{resp.nombre}: línea #DUTY mal formada: '{linea}'")
            if resp.reinicio.wait((int(m.group(1)) + MARGEN_DUTY_MS) / 1000):
                raise RuntimeError(f"{resp.nombre} se ha reiniciado antes del START del iniciador")
        orden(ini, "START", f"OK,START,{p.id}", "ERR,START")
        limite = 1.5 * p.n * p.ciclo_s(guarda_ms, gap_ms) + 30.0
        fin = time.monotonic() + limite
        while time.monotonic() < fin:
            if ini.reinicio.is_set() or resp.reinicio.is_set():
                raise RuntimeError("una placa se ha reiniciado (línea EFUSE MAC a mitad de punto)")
            linea = ini.esperar(("END,",), 0.5)
            if linea:
                campos = dict(c.split("=", 1) for c in linea.split(",") if "=" in c)
                fila.update(resultado="OK", enviados=campos.get("enviados", ""), pong_ok=campos.get("pong_ok", ""))
                break
        else:
            raise RuntimeError(f"sin END en {limite:.0f} s")
    except Exception as e:  # RuntimeError propio o error del puerto serie: el punto falla, el barrido sigue
        fila.update(resultado="FALLO", detalle=str(e))
    finally:
        for pl in (ini, resp):
            try:
                pl.enviar("STOP")
                pl.esperar(("OK,STOP",), 3.0)
            except Exception:
                pass
        fila["fin"] = datetime.now().strftime("%H:%M:%S")
    return fila


def horas_log(ruta: Path) -> tuple[str, str]:
    horas = [l[:12] for l in ruta.read_text(encoding="ascii", errors="replace").splitlines() if l[12:15] == " > "]
    return (horas[0], horas[-1]) if horas else ("-", "-")


def escribir_readme(salida: Path, placas: list[Placa], plan: Path, sha_plan: str, filas: list[dict]) -> None:
    lineas = [
        f"# {salida.name} — Barrido v1 de enlace_v1",
        "",
        "Logs en bruto de `tools/barrido_enlace.py` con el firmware `firmware/enlace_v1` (cada línea con la hora",
        "del PC, `HH:MM:SS.mmm > `). **No se editan.** La placa sale de la MAC (`ID?` / `EFUSE MAC:`).",
        f"Plan: `{plan.name}` (copia en esta carpeta), SHA-256 `{sha_plan}`. Resumen por punto en `sesion.csv`.",
        "",
        "| Fichero | Placa (MAC) | COM | Primera hora | Última hora | Uso | SHA-256 |",
        "|---|---|---|---|---|---|---|",
    ]
    for pl in placas:
        h0, h1 = horas_log(pl.ruta_log)
        sha = hashlib.sha256(pl.ruta_log.read_bytes()).hexdigest()
        rol = "iniciador" if pl.nombre == placas[0].nombre else "respondedor"
        lineas.append(f"| `{pl.ruta_log.name}` | {pl.nombre} ({pl.mac}) | {pl.puerto} | {h0} | {h1} | "
                      f"Barrido v1, {rol} | `{sha}` |")
    fallidos = [f["id"] for f in filas if f["resultado"] != "OK"]
    lineas += ["", f"Puntos: {len(filas)}; fallidos: {', '.join(map(str, fallidos)) if fallidos else 'ninguno'}.", ""]
    (salida / "README.md").write_text("\n".join(lineas), encoding="utf-8")


def ejecutar(args, puntos: list[Punto]) -> int:
    serial = importar_serial()
    import serial.tools.list_ports as lp

    nombre_a_mac = {v: k for k, v in PLACAS.items()}
    for n in (args.iniciador, args.respondedor):
        if n not in nombre_a_mac:
            raise ErrorEntrada(f"placa {n} desconocida (N1-N4)")
    if args.iniciador == args.respondedor:
        raise ErrorEntrada("el iniciador y el respondedor deben ser placas distintas")

    if args.puertos:
        candidatos = [p.strip() for p in args.puertos.split(",") if p.strip()]
    else:
        candidatos = [p.device for p in lp.comports() if p.vid == VID_SILABS]
    print(f"Puertos a consultar: {', '.join(candidatos) or 'ninguno'}")
    encontrados: dict[str, str] = {}
    for puerto in candidatos:
        mac = preguntar_mac(serial, puerto)
        print(f"  {puerto}: {mac or 'sin respuesta'}{' -> ' + PLACAS[mac] if mac in PLACAS else ''}")
        if mac in PLACAS:
            encontrados[PLACAS[mac]] = puerto
    for n in (args.iniciador, args.respondedor):
        if n not in encontrados:
            raise ErrorEntrada(f"no se ha encontrado {n} ({nombre_a_mac[n]}) en ningún puerto")

    print(f"\nIniciador {args.iniciador} en {encontrados[args.iniciador]}; respondedor {args.respondedor} en "
          f"{encontrados[args.respondedor]}.")
    respuesta = input("¿Antenas conectadas en las DOS placas? Escribe 'si' para empezar: ").strip().lower()
    if respuesta != "si":
        print("Cancelado: no se ha transmitido nada.")
        return 1

    salida = Path(args.salida or f"data/{datetime.now():%Y-%m-%d}_barrido_v1")
    salida.mkdir(parents=True, exist_ok=True)
    marca = datetime.now().strftime("%y%m%d-%H%M%S")
    ini = Placa(serial, args.iniciador, nombre_a_mac[args.iniciador], encontrados[args.iniciador],
                salida / f"enlace-{args.iniciador}-{marca}.log")
    resp = Placa(serial, args.respondedor, nombre_a_mac[args.respondedor], encontrados[args.respondedor],
                 salida / f"enlace-{args.respondedor}-{marca}.log")
    filas: list[dict] = []
    try:
        for p in puntos:
            print(f"Punto {p.id} ({p.nota}): ", end="", flush=True)
            fila = ejecutar_punto(p, ini, resp, args.guarda_ms, args.gap_ms)
            filas.append(fila)
            print(f"{fila['resultado']} {fila['pong_ok']}/{fila['enviados']} {fila['detalle']}")
    except KeyboardInterrupt:
        print("\nInterrumpido: se manda STOP a las dos placas.")
    finally:
        for pl in (ini, resp):
            try:
                pl.enviar("STOP")
                time.sleep(0.3)
            except Exception:
                pass
            pl.cerrar()

    plan_copia = salida / f"plan_{args.plan.name}"
    shutil.copyfile(args.plan, plan_copia)
    sha_plan = hashlib.sha256(args.plan.read_bytes()).hexdigest()
    with (salida / "sesion.csv").open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=["id", "nota", "inicio", "fin", "resultado", "enviados", "pong_ok", "detalle"])
        w.writeheader()
        w.writerows(filas)
    escribir_readme(salida, [ini, resp], args.plan, sha_plan, filas)
    print(f"\nLogs y resumen en {salida}")
    return 0 if filas and len(filas) == len(puntos) and all(f["resultado"] == "OK" for f in filas) else 2


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Barrido del enlace LoRa con firmware/enlace_v1.")
    ap.add_argument("--plan", type=Path, default=Path("tools/planes/barrido_v1.csv"))
    ap.add_argument("--solo-estimar", action="store_true", help="validar el plan y estimar la duración, sin puertos")
    ap.add_argument("--iniciador", help="placa iniciadora (N1-N4)")
    ap.add_argument("--respondedor", help="placa respondedora (N1-N4)")
    ap.add_argument("--salida", help="carpeta de logs (por defecto data/AAAA-MM-DD_barrido_v1)")
    ap.add_argument("--puntos", help="ids a ejecutar, separados por comas (por defecto, todos)")
    ap.add_argument("--puertos", help="puertos a consultar (por defecto, los CP210x); la placa se identifica por MAC")
    ap.add_argument("--guarda-ms", type=int, default=GUARDA_MS)
    ap.add_argument("--gap-ms", type=int, default=0)
    args = ap.parse_args(argv)

    try:
        puntos = leer_plan(args.plan)
        if args.puntos:
            quiero = {int(x) for x in args.puntos.split(",")}
            puntos = [p for p in puntos if p.id in quiero]
            if not puntos:
                raise ErrorEntrada("--puntos no coincide con ningún id del plan")
        if not 0 <= args.guarda_ms <= 1000 or not 0 <= args.gap_ms <= 600000:
            raise ErrorEntrada("--guarda-ms debe estar en [0, 1000] y --gap-ms en [0, 600000]")
        # Comprobación de la réplica del ToA con el valor medido por RadioLib en validacion_v3 (CLAUDE.md)
        if toa_us(10, 125, 6, 4, pre=12) != 247808:
            raise ErrorEntrada("la réplica de calculateTimeOnAir no reproduce 247808 us (validacion_v3)")
        print(f"Plan {args.plan} (SHA-256 {hashlib.sha256(args.plan.read_bytes()).hexdigest()})\n")
        estimar(puntos, args.guarda_ms, args.gap_ms)
        if args.solo_estimar:
            return 0
        if not args.iniciador or not args.respondedor:
            raise ErrorEntrada("faltan --iniciador y --respondedor (o usa --solo-estimar)")
        return ejecutar(args, puntos)
    except ErrorEntrada as e:
        print(f"ERROR: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
