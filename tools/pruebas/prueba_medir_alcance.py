#!/usr/bin/env python3
"""Pruebas de tools/medir_alcance.py sin placas: python tools/pruebas/prueba_medir_alcance.py [-v]

SIMULACIÓN: 'Mundo' imita el puerto serie de N1 y las reglas de N2 (contadores, CIERRE, reinicios, SF). Ejercita el
script de verdad, pero no el firmware ni la radio. No abre ningún puerto.
"""
import contextlib
import io
import queue
import random
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import medir_alcance as m  # noqa: E402

MAC_N1 = next(k for k, v in m.PLACAS.items() if v == "N1")
SI = lambda seq: True  # noqa: E731
NO = lambda seq: False  # noqa: E731


class Guion:
    """Qué pasa en un bloque: ida/vuelta(seq) -> llega; cierre(intento) -> responde; extras."""
    def __init__(self, ida=SI, vuelta=SI, cierre=SI, duty=(), reinicio_en=None, corte_en=None, ajeno=False, ctrl_c_en=None,
                 corte_tras_end=False, reinicio_n1_en=None, senal=(0, 0)):
        self.senal = senal          # dB que se suman a la señal de ida y a la de vuelta
        self.corte_tras_end, self.reinicio_n1_en = corte_tras_end, reinicio_n1_en
        self.ida, self.vuelta, self.cierre, self.duty = ida, vuelta, cierre, duty
        self.reinicio_en, self.corte_en, self.ajeno, self.ctrl_c_en = reinicio_en, corte_en, ajeno, ctrl_c_en


class Mundo:
    """Hace de módulo 'serial', de N1 y de N2."""
    SerialException = OSError

    def __init__(self, guiones=(), sf_n2=7, rxgain="0x96"):
        self.guiones, self.sf_n2, self.rxgain = list(guiones), sf_n2, rxgain
        self.arr, self.bloque, self.rx, self.duty = 10, None, 0, 0
        self.cfgs, self.sale, self.cfg = [], queue.Queue(), None
        self.cortado = False        # con el USB desconectado, escribir también falla
        self.configurado = False    # como en el firmware: START solo tras una CFG, y END o STOP la consumen
        self.medida = (-100.0, -5.0, -106.0)
        mundo = self

        class Serial:
            def open(self): mundo.sale = queue.Queue()
            def close(self): pass
            def reset_input_buffer(self): pass

            def write(self, b):
                if mundo.cortado:
                    raise OSError("puerto desconectado")
                mundo.orden(b.decode().strip())

            def readline(self):
                try:
                    x = mundo.sale.get(timeout=0.01)
                except queue.Empty:
                    return b""
                if isinstance(x, Exception):
                    raise x
                return (x + "\r\n").encode()
        self.Serial = Serial

    def di(self, x): self.sale.put(x)

    def cortar(self):
        self.cortado = True
        self.di(OSError("puerto desconectado"))

    def ev(self, seq, dir_, tipo, res, med=None, rem=None, cont=None, pot=""):
        f = lambda t: ["", "", ""] if t is None else [f"{t[0]:.1f}", f"{t[1]:.2f}", f"{t[2]:.1f}"]  # noqa: E731
        c = ["", "", "", "", ""] if cont is None else cont
        self.di(",".join(map(str, ["EV", 1, "I", self.cfg[0], seq, dir_, tipo, res, *f(med), *f(rem), *c, pot,
                                   "", "", "", "", "", "", 32])))

    def cont(self, conoce): return [self.rx if conoce else 0, self.duty if conoce else 0, 0, self.arr, 6 + conoce]

    def orden(self, l):
        if l == "ID?":
            self.di(f"#ID,mac={MAC_N1},fw=enlace_v2,rol=iniciador")
        elif l == "STATUS?":
            self.di(f"#STATUS,estado=IDLE,radio=OK,rxgain={self.rxgain}")
        elif l == "STOP":
            self.configurado = False
            self.di("OK,STOP")
        elif l.startswith("CFG,"):
            self.cfg = tuple(int(x) for x in l[4:].split(","))
            self.cfgs.append(self.cfg)
            self.configurado = True
            b, sf, p, r, n = self.cfg
            self.di(f"OK,CFG,{b},sf={sf},p={p},p_resp={r},n={n},toa_us={m.toa_us(sf, 125, 5, 32)},espera_ms=1,rxgain={self.rxgain}")
        elif l == "START" and not self.configurado:
            self.di("ERR,START,E_ESTADO,estado IDLE: hace falta una CFG valida y ningun bloque en marcha")
        elif l == "START":
            self.configurado = False
            self.di(f"OK,START,{self.cfg[0]}")
            self.bloque_entero()

    def bloque_entero(self):
        b, sf, p, _r, n = self.cfg
        g = self.guiones.pop(0) if self.guiones else Guion()
        oye = sf == self.sf_n2
        pong_ok = 0
        for s in range(n):
            if g.corte_en == s:
                self.cortar()
                return
            if g.reinicio_n1_en == s:
                self.di(f"EFUSE MAC: {MAC_N1}")
                return
            if g.ctrl_c_en == s:
                self.di("EV,CTRL-C")
                return
            if g.reinicio_en == s:
                self.arr, self.bloque, self.rx, self.duty = (self.arr + 1) % 256, None, 0, 0
            self.ev(s, "TX", "PING", "OK", pot=p)
            if g.ajeno and s == 0:
                self.ev("", "RX", "?", "AJENO:bloque", med=self.medida)
            if oye and g.ida(s):
                if self.bloque != b:
                    self.bloque, self.rx, self.duty = b, 0, 0
                self.rx += 1
                if s in g.duty:
                    self.duty += 1
                elif g.vuelta(s):
                    rs, sn, sg = self.medida
                    self.ev(s, "RX", "PONG", "OK", (rs + g.senal[1], sn, sg + g.senal[1]),
                            (rs + g.senal[0], sn, sg + g.senal[0]), self.cont(True), p)
                    pong_ok += 1
                    continue
            self.ev(s, "RX", "PONG", "TIMEOUT")
        ok = False
        for i in range(5):
            self.ev(i, "TX", "CIERRE", "OK", pot=13)
            if oye and g.cierre(i):
                ok = True
                fuerte = (-40.0, 12.0, -40.0)       # no debe contaminar las medias
                self.ev(i, "RX", "RESUMEN", "OK", fuerte, fuerte, self.cont(self.bloque == b), 13)
                break
            self.ev(i, "RX", "RESUMEN", "TIMEOUT")
        self.di(f"END,{b},enviados={n},pong_ok={pong_ok},cierre={'OK' if ok else 'FALLO'},intentos={i + 1}")
        if g.corte_tras_end:
            self.cortar()


class Usuario:
    """Contesta a input(): primera regla cuyo texto aparece en la pregunta. Una lista se consume en orden."""
    BASE = {"Antenas": "si", "SF del recorrido": "7", "junto a N2": "s", "Distancia: m": "m", "Distancia N1-N2": "100",
            "Altura": "1,5", "Notas": "campo", "Bloque extra": "n", "otro punto": "t", "Otro recorrido": "n",
            "Seguir ese recorrido": "s", "Completarlo": "s", "Repetirlo": "n", "Guardarlas": "s", "repetir, c": "x",
            "Intro": "", "correcto?": "s", "Saltarla": "s"}

    def __init__(self, **reglas):
        self.reglas = {k.replace("_", " "): v for k, v in reglas.items()}
        self.preguntas = []

    def __call__(self, texto=""):
        self.preguntas.append(texto)
        for tabla in (self.reglas, self.BASE):
            for k, v in tabla.items():
                if k in texto:
                    return v.pop(0) if isinstance(v, list) and v else self.BASE.get(k, "") if isinstance(v, list) else v
        raise AssertionError(f"pregunta inesperada: {texto!r}")


class ConCarpeta(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name) / "sesion"
        self.addCleanup(self.tmp.cleanup)

    def medir(self, mundo, usuario=None, *extra):
        usuario = usuario or Usuario()
        args = ["--puerto", "FALSO", "--salida", str(self.dir), *extra]
        salida = io.StringIO()
        real = m.leer_ev

        def leer_ev(linea):
            if linea == "EV,CTRL-C":
                raise KeyboardInterrupt
            return real(linea)
        with mock.patch("builtins.input", usuario), mock.patch.object(m, "importar_serial", lambda: mundo), \
                mock.patch.object(m, "leer_ev", leer_ev), contextlib.redirect_stdout(salida), \
                contextlib.redirect_stderr(salida):
            codigo = m.main(args)
        return codigo, salida.getvalue()

    def analizar(self, *extra):
        salida = io.StringIO()
        with contextlib.redirect_stdout(salida), contextlib.redirect_stderr(salida):
            codigo = m.main(["--analizar", str(self.dir), *extra])
        return codigo, salida.getvalue()

    def bloques(self, uso="principal"):
        return [b for b in m.leer_csv(self.dir / "bloques.csv") if b["uso"] == uso]


COMP = Guion    # bloque de comprobación junto a N2


class Medida(ConCarpeta):
    def test_bloque_perfecto(self):
        w = Mundo()
        c, t = self.medir(w)
        self.assertEqual(c, 0, t)
        self.assertEqual([x[1:] for x in w.cfgs], [(7, -9, -9, 5)] + [(7, -9, -9, 25)] * 4)     # n por defecto
        self.assertIn("PER ida (N1>N2):    0,0 % (0/25", t)
        self.assertEqual({b["validez"] for b in self.bloques()}, {"OK"})
        ids = [x[0] for x in w.cfgs]
        self.assertEqual(ids, [(ids[0] + i) % 65536 for i in range(5)])
        c, t = self.analizar()
        self.assertEqual(c, 0, t)
        self.assertIn("ALCANCE SF7 N1>N2 a -9 dBm configurados (PER <= 10 %): al menos 100 m", t)

    def test_start_tras_end_sin_cfg(self):
        w = Mundo()
        w.orden("CFG,5,7,-9,-9,3")
        w.orden("START")
        lineas = [w.sale.get_nowait() for _ in range(w.sale.qsize())]
        self.assertTrue(lineas[-1].startswith("END,5,enviados=3,pong_ok=3,cierre=OK"), lineas[-1])
        w.orden("START")
        self.assertTrue(w.sale.get_nowait().startswith("ERR,START,E_ESTADO"))
        self.assertTrue(w.sale.empty())             # ningún PING más
        self.assertEqual(w.rx, 3)                   # N2 no acumula
        w.orden("CFG,6,7,-9,-9,3")
        w.orden("START")
        self.assertTrue(w.sale.get_nowait().startswith("OK,CFG,6"))
        self.assertEqual(w.sale.get_nowait(), "OK,START,6")

    def test_perdidas_en_cada_sentido(self):
        g = Guion(ida=lambda s: s >= 5, vuelta=lambda s: s % 2 == 1)      # R = 20; PONG de seq impares >= 5: 10
        _, t = self.medir(Mundo([COMP(), g]))
        self.assertIn("PER ida (N1>N2):    20,0 % (5/25", t)
        self.assertIn("PER vuelta (N2>N1): 50,0 % (10/20", t)
        self.assertIn("PER ida y vuelta:   60,0 % (15/25)", t)

    def test_duty_no_es_perdida(self):
        _, t = self.medir(Mundo([COMP(), Guion(duty=(0, 1))]))
        self.assertIn("PER vuelta (N2>N1): 0,0 % (0/23", t)
        self.assertIn("2 PONG no emitidos por duty cycle", t)

    def test_ultimos_pong_perdidos_con_resumen(self):
        _, t = self.medir(Mundo([COMP(), Guion(vuelta=lambda s: s < 20)]))
        self.assertIn("PER ida (N1>N2):    0,0 % (0/25", t)
        self.assertIn("PER vuelta (N2>N1): 20,0 % (5/25", t)

    def test_cero_recibidos_con_resumen(self):
        _, t = self.medir(Mundo([COMP(), Guion(ida=NO)]))
        self.assertIn("PER ida (N1>N2):    100,0 % (25/25", t)
        self.assertIn("N2 no emitió ningún PONG", t)

    def test_cierres_fallidos_con_pong(self):
        _, t = self.medir(Mundo([COMP(), Guion(vuelta=lambda s: s < 20, cierre=NO)]))
        self.assertIn("PER ida (N1>N2):    INTERVALO 0,0 %–20,0 %", t)
        self.assertIn("PER vuelta (N2>N1): INTERVALO 0,0 %–20,0 %", t)
        self.assertIn("los 5 cierres han fallado", t)

    def test_cierres_fallidos_sin_pong(self):
        _, t = self.medir(Mundo([COMP(), Guion(ida=NO, cierre=NO)]))
        self.assertIn("PER ida (N1>N2):    INTERVALO 0,0 %–100,0 %", t)
        self.assertIn("PER vuelta (N2>N1): sin determinar", t)
        self.assertIn("SF distinto en N2", t)

    def test_cierre_en_el_ultimo_intento_y_ajeno(self):
        _, t = self.medir(Mundo([COMP(), Guion(cierre=lambda i: i == 4, ajeno=True)]))
        self.assertIn("cierre 5: respondido", t)
        self.assertIn("AJENO:bloque", t)
        self.assertIn("PER ida (N1>N2):    0,0 % (0/25", t)

    def test_cierre_no_cuenta_en_la_senal(self):
        _, t = self.medir(Mundo())
        self.assertIn("SignalRssiPkt -106.0 (mín -106.0); SNR -5.0 (mín -5.0); RssiPkt -100.0 (mín -100.0); P contraste -106.2", t)
        self.assertNotIn("-40.0", t)

    def test_reinicio_de_n2(self):
        for nombre, g in (("a mitad", Guion(reinicio_en=10)), ("antes del primer PONG", Guion(reinicio_en=0))):
            with self.subTest(nombre):
                self.dir = Path(self.tmp.name) / nombre
                u = Usuario(Repetirlo=["s"])
                c, t = self.medir(Mundo([COMP(), g]), u)
                self.assertEqual(c, 0, t)
                self.assertEqual([b["validez"] for b in self.bloques()], ["NO VALIDO"] + ["OK"] * 4)
                self.assertIn("N2 se ha reiniciado (arranques 10 > 11)", t)
                c, t = self.analizar()
                self.assertIn("Excluido el bloque", t)
                self.assertIn("(0/100;", t)

    def test_sf_distinto_en_la_comprobacion(self):
        w = Mundo(sf_n2=10)
        _, t = self.medir(w)
        self.assertIn("Los SF PUEDEN NO COINCIDIR", t)
        self.assertEqual(len(w.cfgs), 1)            # el usuario deja el recorrido

    def test_corte_y_reanudacion(self):
        c, t = self.medir(Mundo([COMP(), Guion(), Guion(corte_en=7)]))
        self.assertEqual(c, 2, t)
        self.assertEqual([b["validez"] for b in self.bloques()], ["OK", "FALLO"])
        self.assertEqual(self.bloques()[1]["enviados"], "7")
        w = Mundo()
        c, t = self.medir(w)
        self.assertEqual(c, 0, t)
        self.assertIn("Se reanuda", t)
        self.assertEqual([(b["punto"], b["rep"]) for b in self.bloques() if b["validez"] == "OK"],
                         [("1", "1"), ("1", "2"), ("1", "3"), ("1", "4")])
        self.assertEqual(len(w.cfgs), 1 + 3)        # comprobación y los tres que faltaban
        c, t = self.analizar()
        self.assertEqual(c, 0, t)
        self.assertIn("(0/100;", t)

    def test_corte_a_mitad(self):
        """No se pierde ninguna línea recibida antes del corte, aunque el script vaya retrasado al leer la cola."""
        real = m.Medidor.mostrar
        for nombre, lento in (("normal", False), ("script retrasado", True)):
            for corte, texto in ((Guion(corte_en=7), "desconectado"), (Guion(reinicio_n1_en=7), "reiniciado")):
                with self.subTest(nombre, corte=texto):
                    self.dir = Path(self.tmp.name) / f"{texto}{lento}"

                    def mostrar(e):
                        time.sleep(0.005 if lento else 0)
                        real(e)
                    with mock.patch.object(m.Medidor, "mostrar", staticmethod(mostrar)):
                        c, t = self.medir(Mundo([COMP(), corte]))
                    self.assertEqual(c, 2, t)
                    b, = self.bloques()
                    self.assertEqual((b["validez"], b["enviados"], b["pong_ok"], b["ping_rx"], b["cierre"]),
                                     ("FALLO", "7", "7", "7", "FALLO"))
                    self.assertIn(f"{texto} a mitad de bloque", b["detalle"])

    def test_corte_tras_end(self):
        """Si END llegó antes que el corte, el bloque está terminado y es válido."""
        c, t = self.medir(Mundo([COMP(), Guion(corte_tras_end=True)]))
        self.assertEqual(c, 2, t)
        b = self.bloques()
        self.assertEqual((b[0]["validez"], b[0]["enviados"], b[0]["pong_ok"], b[0]["cierre"]), ("OK", "25", "25", "OK"))
        self.assertEqual([(x["validez"], x["enviados"]) for x in b[1:]], [("FALLO", "0")])  # el siguiente ya no sale
        w = Mundo()
        c, t = self.medir(w)                        # al reanudar no se repite el terminado
        self.assertEqual((c, len(w.cfgs)), (0, 1 + 3), t)

    def test_ctrl_c_guarda_lo_medido(self):
        c, t = self.medir(Mundo([COMP(), Guion(), Guion(ctrl_c_en=3)]))
        self.assertEqual(c, 2, t)
        self.assertEqual([b["validez"] for b in self.bloques()], ["OK", "FALLO"])

    def test_se_guarda_tras_cada_bloque(self):
        vistos = []
        real = m.Medidor.resumir

        def espia(b, fila):
            vistos.append(len(m.leer_csv(self.dir / "bloques.csv")))
            self.assertTrue((self.dir / "README.md").is_file())
            real(b, fila)
        with mock.patch.object(m.Medidor, "resumir", staticmethod(espia)):
            self.medir(Mundo())
        self.assertEqual(vistos, [1, 2, 3, 4, 5])

    def test_bloque_extra(self):
        w = Mundo()
        _, t = self.medir(w, Usuario(Bloque_extra="s"))
        self.assertEqual(w.cfgs[-1][1:], (7, 13, 13, 25))
        self.assertIn("el cierre no tiene margen extra", t)
        _, t = self.analizar()
        self.assertIn("extra      SF7   13 dBm", t)
        self.assertIn("SignalRssiPkt medio -106.0 dBm", t)      # y no RssiPkt (-100) ni el contraste (-106,2)

    def test_sf10_y_dos_distancias_sin_pong(self):
        mudo = Guion(ida=NO, cierre=NO)
        w = Mundo([COMP()] + [Guion()] * 4 + [mudo] * 8, sf_n2=10)
        u = Usuario(SF_del_recorrido="1", otro_punto=["o", "o", ""])
        u.reglas["Distancia N1"] = ["500", "1000", "1500"]
        c, t = self.medir(w, u)
        self.assertEqual(c, 0, t)
        self.assertEqual({x[4] for x in w.cfgs[1:]}, {15})
        self.assertEqual(t.count("PROPONGO TERMINAR"), 1)
        self.assertEqual(len(w.cfgs), 13)
        self.assertFalse(any("Bloque extra" in p for p in u.preguntas))      # solo en SF7
        c, t = self.analizar()
        self.assertIn("ALCANCE SF10 N1>N2 a -9 dBm configurados (PER <= 10 %): 500 m", t)
        self.assertIn("no se puede saber si PER <= 10 %", t)

    def test_confirmar_distancia(self):
        """Se repite la distancia; si no supera la de un punto anterior del recorrido, avisa antes de confirmar."""
        u = Usuario(otro_punto=["o", "o", "t"], correcto=["n", "s", "", "s", "", "s"])
        u.reglas["Distancia N1"] = ["50", "5", "5", "2,04"]         # 50 se rechaza; en el 2 y el 3, Intro no basta
        c, t = self.medir(Mundo(), u)
        self.assertEqual(c, 0, t)
        self.assertEqual([p["distancia_m"] for p in m.leer_csv(self.dir / "puntos.csv")], ["5.0", "5.0", "2.04"])
        q = [p for p in u.preguntas if "correcto" in p]
        self.assertEqual(q, ["Punto 1 a 50,0 m, ¿correcto? [s/n] (s): ", "Punto 1 a 5,0 m, ¿correcto? [s/n] (s): "]
                         + ["Punto 2 a 5,0 m, ¿correcto? [s/n]: "] * 2 + ["Punto 3 a 2,04 m, ¿correcto? [s/n]: "] * 2)
        self.assertEqual(t.count("AVISO: es IGUAL que la del punto 1 (5 m)."), 1)
        self.assertEqual(t.count("AVISO: es MENOR que la del punto"), 2)
        self.assertIn("MENOR que la del punto 2 (5 m)", t)

    def test_distancia_mayor_u_otro_recorrido_sin_aviso(self):
        u = Usuario(otro_punto=["o", "t", "t"], Otro_recorrido=["s", "n"], Seguir_ese_recorrido="n")
        u.reglas["Distancia N1"] = ["5", "10", "5"]                 # el último, en un recorrido nuevo
        c, t = self.medir(Mundo(), u)
        self.assertEqual(c, 0, t)
        self.assertEqual([p["recorrido"] for p in m.leer_csv(self.dir / "puntos.csv")], ["1", "1", "2"])
        self.assertNotIn("AVISO: es", t)

    def test_rechazar_distancia_gps_pide_las_dos_posiciones(self):
        u = Usuario(correcto=["n", "s"])
        u.reglas |= {"Distancia: m": "g", "Posición de N2": ["10, 20", "12.345678, 98.765432"],
                     "Posición de N1": "12.346578, 98.765432"}
        c, t = self.medir(Mundo(), u)
        self.assertEqual(c, 0, t)
        self.assertEqual([p["distancia_m"] for p in m.leer_csv(self.dir / "puntos.csv")], ["100.1"])

    def test_saltar_la_comprobacion(self):
        """Recorrido nuevo: avisa y pide confirmar. Al reanudar, como antes."""
        w, u = Mundo([Guion(), Guion(corte_en=7)]), Usuario(junto_a_N2="n")
        c, t = self.medir(w, u)
        self.assertEqual((c, len(w.cfgs)), (2, 2), t)
        self.assertIn("te saltas la comprobación del SF", t)
        self.assertEqual(sum("Saltarla" in p for p in u.preguntas), 1)
        self.assertEqual(self.bloques("comprobacion"), [])
        w, u = Mundo(), Usuario(junto_a_N2="n")
        c, t = self.medir(w, u)                     # reanudar
        self.assertEqual((c, len(w.cfgs)), (0, 3), t)
        self.assertNotIn("te saltas", t)
        self.assertFalse(any("Saltarla" in p for p in u.preguntas))

    def test_arrepentirse_de_saltar_la_comprobacion(self):
        w, u = Mundo(), Usuario(junto_a_N2=["n", "s"], Saltarla="")     # Intro = no saltarla
        c, t = self.medir(w, u)
        self.assertEqual(c, 0, t)
        self.assertEqual(w.cfgs[0][4], 5)
        self.assertEqual(len(self.bloques("comprobacion")), 1)

    def test_aviso_de_senal(self):
        """Más de 10 dB: solo avisa. Los 10 dB justos no avisan. Cada sentido se mira por separado."""
        w = Mundo([COMP(), Guion(), Guion(senal=(-10, 10)), Guion(senal=(-16, 0)), Guion()])
        u = Usuario()
        c, t = self.medir(w, u)
        self.assertEqual(c, 0, t)
        self.assertEqual(t.count("Mira qué ha pasado y anótalo"), 1)
        # ida: -122 frente a la mediana de -106 y -116
        self.assertIn("AVISO: N1>N2: SignalRssiPkt medio -122.0 dBm, a -11.0 dB de la mediana (-111.0 dBm) de los otros "
                      "bloques del punto (2).", t)
        self.assertEqual([b["validez"] for b in self.bloques()], ["OK"] * 4)
        self.assertEqual(len(w.cfgs), 5)            # no se repite ningún bloque
        self.assertFalse(any("Repetirlo" in p for p in u.preguntas))
        c, t = self.analizar()
        self.assertEqual(c, 0, t)
        self.assertIn("(0/100;", t)                 # y entra en el análisis

    def test_aviso_de_senal_otra_potencia_u_otro_punto(self):
        fuerte = Guion(senal=(30, 30))
        u = Usuario(Bloque_extra=["s", "n"], otro_punto=["o", "t"])
        u.reglas["Distancia N1"] = ["5", "10"]
        c, t = self.medir(Mundo([COMP()] + [Guion()] * 4 + [fuerte] * 5), u)
        self.assertEqual(c, 0, t)
        self.assertNotIn("Mira qué ha pasado", t)

    def test_aviso_de_senal_al_reanudar(self):
        """La mediana usa los bloques de antes del corte (se leen del log), pero no el interrumpido."""
        self.medir(Mundo([COMP(), Guion(), Guion(senal=(-40, -40), corte_en=7)]))
        c, t = self.medir(Mundo([COMP(), Guion(senal=(-15, -15))]))
        self.assertEqual(c, 0, t)
        self.assertIn("medio -121.0 dBm, a -15.0 dB de la mediana (-106.0 dBm) de los otros bloques del punto (1)", t)

    def test_coordenadas(self):
        for guardar in (False, True):
            with self.subTest(guardar=guardar):
                self.dir = Path(self.tmp.name) / f"gps{guardar}"
                u = Usuario()
                u.reglas = {"Distancia: m": "g", "Posición de N2": "12.345678, 98.765432", "Posición de N1": "12.346578, 98.765432"}
                extra = ["--con-coordenadas"] if guardar else []
                c, t = self.medir(Mundo(), u, *extra)
                self.assertEqual(c, 0, t)
                self.assertEqual(m.leer_csv(self.dir / "puntos.csv")[0]["distancia_m"], "100.1")
                with contextlib.redirect_stdout(io.StringIO()):
                    m.main(["--analizar", str(self.dir), "--out", str(self.dir.parent / f"out{guardar}" / "x.csv")])
                con = [f.name for f in [*self.dir.iterdir(), *(self.dir.parent / f"out{guardar}").iterdir()]
                       if any(x in f.read_text(encoding="utf-8-sig") for x in ("12.34", "98.76", "12,34", "98,76"))]
                self.assertEqual(con, ["coordenadas.csv"] if guardar else [])

    def test_readme_y_rxgain(self):
        self.medir(Mundo())
        r = (self.dir / "README.md").read_text(encoding="utf-8")
        self.assertIn("**Modo de ganancia de recepción:** N1: Boosted (registro 0x08AC = 0x96); N2: Boosted.", r)
        self.assertIn("Coordenadas: no se guardan", r)
        for f in [*self.dir.glob("*.log"), self.dir / "bloques.csv"]:
            self.assertIn(m.hashlib.sha256(f.read_bytes()).hexdigest(), r)
        self.dir = Path(self.tmp.name) / "ahorro"
        w = Mundo(rxgain="0x94")
        c, t = self.medir(w)
        self.assertEqual((c, w.cfgs), (1, []), t)       # sin Boosted no se manda ninguna CFG
        self.assertIn("no está en Rx Boosted", t)

    def test_sin_antenas_no_transmite(self):
        w = Mundo()
        c, _ = self.medir(w, Usuario(Antenas="no"))
        self.assertEqual((c, w.cfgs), (1, []))

    def test_referencia(self):
        w = Mundo()
        real = w.orden

        def orden(l):               # el usuario cambia el SF de N2 antes de la comprobación de SF10
            if l.startswith("CFG,"):
                w.sf_n2 = int(l.split(",")[2])
            real(l)
        w.orden = orden
        c, t = self.medir(w, None, "--referencia")
        self.assertEqual(c, 0, t)
        self.assertEqual([x[1:] for x in w.cfgs if x[4] != 5],
                         [(7, -9, -9, 30), (7, 0, 0, 30), (7, 13, 13, 30), (10, -9, -9, 30)])
        c, t = self.analizar()
        self.assertEqual(c, 0, t)
        self.assertIn("0 dBm N1>N2: v1 -33.90 dBm, v2 -106.00 dBm", t)
        self.assertIn("13 dBm N2>N1: v1 -22.00 dBm", t)

    def test_analisis_detecta_log_alterado(self):
        self.medir(Mundo())
        log = next(self.dir.glob("*.log"))
        bid = self.bloques()[0]["bloque"]
        l = log.read_bytes().splitlines(keepends=True)
        i = next(i for i, x in enumerate(l) if f",I,{bid},3,TX,PING".encode() in x)
        log.write_bytes(b"".join(l[:i] + l[i + 1:]))
        c, t = self.analizar()
        self.assertEqual(c, 2, t)
        self.assertIn("DESCUADRE", t)
        self.assertIn("(0/75;", t)          # el bloque alterado no entra en la suma

    def test_out_dentro_de_data(self):
        self.medir(Mundo())
        self.assertEqual(self.analizar("--out", str(self.dir / "x.csv"))[0], 1)


def cu(perd, tot, sin_aclarar=0):
    """Cuenta de ida con 'perd' pérdidas seguras y 'sin_aclarar' dudosas."""
    return m.Cuenta(tot - perd - sin_aclarar, tot - perd, tot, tot)


class Calculos(unittest.TestCase):
    def test_potencia_de_senal(self):
        for snr, corr in ((13, 0.2124), (0, 3.0103), (-10, 10.4139)):
            self.assertAlmostEqual(m.potencia_senal(-100, snr), -100 - corr, places=4)

    def test_wilson(self):
        for k, n, lo, hi in ((0, 100, 0, .0370), (0, 60, 0, .0602), (10, 100, .0552, .1744), (6, 60, .0466, .2015)):
            a, b = m.wilson(k, n)
            self.assertAlmostEqual(a, lo, places=3)
            self.assertAlmostEqual(b, hi, places=3)

    def alcance(self, **puntos):
        return m.calcular_alcance({float(k[1:]): (c, 4) for k, c in puntos.items()})

    def test_alcance_normal_y_limite(self):
        a = self.alcance(d100=cu(0, 100), d300=cu(10, 100), d500=cu(11, 100))   # 10 % justo cumple
        self.assertEqual((a.texto, a.avisos), ("300 m", []))

    def test_alcance_al_menos(self):
        self.assertEqual(self.alcance(d100=cu(0, 100), d300=cu(3, 100)).texto, "al menos 300 m")

    def test_alcance_no_monotono(self):
        a = self.alcance(d100=cu(0, 100), d300=cu(40, 100), d500=cu(2, 100))
        self.assertEqual(a.texto, "100 m")
        self.assertIn("NO MONÓTONO: 300 m no cumple, pero sí 500 m", a.avisos)

    def test_alcance_falla_el_primero(self):
        a = self.alcance(d100=cu(50, 100))
        self.assertEqual((a.texto, a.distancia_m), ("menos de 100 m", None))

    def test_alcance_intervalo(self):
        a = self.alcance(d100=cu(0, 100), d300=cu(5, 100, 20))      # 5-25 %: no se sabe
        self.assertEqual(a.texto, "100 m")
        self.assertIn("no se puede saber", a.avisos[0])
        self.assertEqual(self.alcance(d100=cu(5, 100, 5)).texto, "al menos 100 m")      # 5-10 %: cumple
        self.assertIs(cu(11, 100, 5).cumple(), False)                                    # 11-16 %: falla

    def test_alcance_faltan_bloques(self):
        a = m.calcular_alcance({100.0: (cu(0, 75), 3)})
        self.assertIn("100 m: solo 3 de 4 bloques válidos", a.avisos)

    def test_suma_de_bloques_exacto_e_intervalo(self):
        s = cu(2, 25) + cu(0, 25, 5)
        self.assertEqual((s.mejor, s.peor, s.exacta), ((2, 50), (7, 50), False))

    def test_haversine(self):
        self.assertAlmostEqual(m.distancia_gps(0, 0, 0, 1), 111195.08, places=1)

    def test_id_de_bloque(self):
        with tempfile.TemporaryDirectory() as d, mock.patch.object(random, "randrange", return_value=65534):
            s = m.Sesion(Path(d), "x")
            s.bloques = [{"bloque": "0"}]
            self.assertEqual([s.id_bloque_libre() for _ in range(3)], [65535, 1, 2])    # da la vuelta y salta el usado


class Firmware(unittest.TestCase):
    """El script y el firmware tienen que usar las mismas constantes y el mismo formato."""
    SRC = Path(__file__).resolve().parents[2] / "firmware/enlace_v2/src"

    def test_campos_ev(self):
        t = (self.SRC / "registro.h").read_text(encoding="utf-8")
        doc = t[t.index("* EV,ms") + 2:t.index(" *  - rssi_pkt")].replace("*", "").replace("\n", "").replace(" ", "")
        self.assertEqual(doc.split(",")[1:], m.CAMPOS_EV[1:])

    def test_end_vuelve_a_idle(self):
        """El simulador supone que tras END hace falta otra CFG: que el firmware diga lo mismo."""
        t = (self.SRC / "main_iniciador.cpp").read_text(encoding="utf-8")
        f = t[t.index("static void siguiente("):t.index("static void transmitir(")]
        self.assertIn("estado = Estado::IDLE;", f[f.index('"END,'):f.index("return;")])
        self.assertEqual(t.count("estado = Estado::CONFIGURADO;"), 1)       # solo en ordenCfg()

    def test_constantes(self):
        t = (self.SRC / "config_enlace.h").read_text(encoding="utf-8")
        for nombre, v in (("BW_KHZ", m.BW_KHZ), ("CR_DEN", m.CR), ("LEN_B", m.LEN_B), ("POT_CIERRE_DBM", m.POT_CIERRE_DBM),
                          ("CIERRE_INTENTOS", m.CIERRE_INTENTOS), ("MARGEN_CICLO_MS", m.MARGEN_CICLO_MS)):
            self.assertRegex(t, rf"\b{nombre}\s*=\s*{v};")
        self.assertRegex(t, rf"869400, 869650, {m.FACTOR},")


if __name__ == "__main__":
    unittest.main()
