// Pruebas de paquete.h y boton.h con static_assert: si algo falla, NO compila. Las ejecuta pruebas/probar.sh con el
// compilador del ESP32-S3 (el PC no tiene g++). No forma parte del firmware.
#include "../src/paquete.h"
#include "../src/boton.h"
using namespace enlace;

constexpr Paquete ejemplo(uint8_t tipo)
{
    return Paquete{ tipo, 0xBEEF, 0x1234, -9, { 251, -49, 255 }, { 258, 3, 7 }, 200, FLAG_BLOQUE | FLAG_BOOSTED | FLAG_NVS };
}
struct Bytes { uint8_t b[LEN_B] = {}; };
constexpr Bytes codifica(const Paquete &p) { Bytes x; construir(x.b, p); return x; }

constexpr bool idaVuelta(uint8_t tipo)
{
    const Paquete p = ejemplo(tipo);
    const Bytes x = codifica(p);
    Paquete q{};
    if (decodificar(x.b, LEN_B, q) != Decod::OK) return false;
    if (q.tipo != p.tipo || q.bloque != p.bloque || q.seq != p.seq || q.pot_dbm != p.pot_dbm) return false;
    const bool r = esRespuesta(tipo);       // PING y CIERRE llevan ceros en 7-16
    return q.med.rssi_raw == (r ? 251 : 0) && q.med.snr_raw == (r ? -49 : 0) && q.med.sig_raw == (r ? 255 : 0) &&
           q.tot.ping_rx == (r ? 258 : 0) && q.tot.pong_duty == (r ? 3 : 0) && q.tot.pong_err == (r ? 7 : 0) &&
           q.arranques == (r ? 200 : 0) && q.flags == (r ? 7 : 0);
}
static_assert(idaVuelta(TIPO_PING),    "PING: codificar y decodificar");
static_assert(idaVuelta(TIPO_PONG),    "PONG: codificar y decodificar");
static_assert(idaVuelta(TIPO_CIERRE),  "CIERRE: codificar y decodificar");
static_assert(idaVuelta(TIPO_RESUMEN), "RESUMEN: codificar y decodificar");

// Posicion exacta de los bytes
constexpr Bytes PONG = codifica(ejemplo(TIPO_PONG));
static_assert(PONG.b[0] == 0xA7 && PONG.b[1] == 0x22, "magic, version y tipo");
static_assert(PONG.b[2] == 0xEF && PONG.b[3] == 0xBE && PONG.b[4] == 0x34 && PONG.b[5] == 0x12, "little-endian");
static_assert(PONG.b[6] == 0xF7, "potencia -9 dBm");
static_assert(PONG.b[7] == 251 && PONG.b[8] == 0xCF && PONG.b[16] == 255, "RssiPkt, SnrPkt y SignalRssiPkt");
static_assert(PONG.b[9] == 2 && PONG.b[10] == 1 && PONG.b[11] == 3 && PONG.b[13] == 7 && PONG.b[14] == 200, "contadores");
static_assert(PONG.b[17] == 0x45 && PONG.b[31] == 0x53, "relleno");

// Paquetes que se rechazan
constexpr Decod altera(int i, uint8_t v, size_t len = LEN_B)
{
    Bytes x = codifica(ejemplo(TIPO_PING));
    x.b[i] = v;
    Paquete q{};
    return decodificar(x.b, len, q);
}
static_assert(altera(0, 0xA7) == Decod::OK, "sin alterar");
static_assert(altera(0, 0xA7, 31) == Decod::LONGITUD, "longitud");
static_assert(altera(0, 0x00) == Decod::MAGIC_MAL, "magic");
static_assert(altera(1, 0x11) == Decod::VERSION_MAL, "version 1 (enlace_v1)");
static_assert(altera(1, 0x20) == Decod::TIPO_MAL && altera(1, 0x25) == Decod::TIPO_MAL, "tipo");
static_assert(altera(6, 14) == Decod::POT_MAL && altera(6, (uint8_t)-10) == Decod::POT_MAL, "potencia fuera de rango");
static_assert(altera(6, 13) == Decod::OK && altera(6, (uint8_t)-9) == Decod::OK, "potencia en los limites");
static_assert(sfValido(7) && sfValido(10) && !sfValido(8) && !sfValido(0) && !sfValido(255), "SF guardado");

// Contadores: solo el primer PING de un bloque nuevo los pone a cero
constexpr bool contadores()
{
    ContadoresBloque c;
    if (c.conoce(0) || c.de(0).ping_rx != 0) return false;             // recien arrancado
    c.ping(5); c.ping(5); c.pongBloqueado(); c.ping(5); c.pongError();
    for (int i = 0; i < 5; i++) {                                      // cinco CIERRE: siempre lo mismo
        const Totales t = c.de(5);
        if (t.ping_rx != 3 || t.pong_duty != 1 || t.pong_err != 1) return false;
    }
    if (c.conoce(6) || c.de(6).ping_rx != 0) return false;             // bloque sin ningun PING recibido
    if (c.de(5).ping_rx != 3) return false;                            // preguntar por el 6 no borra el 5
    c.ping(6);
    return c.conoce(6) && c.de(6).ping_rx == 1 && c.de(6).pong_duty == 0 && c.de(6).pong_err == 0 && !c.conoce(5);
}
static_assert(contadores(), "contadores de bloque");
constexpr bool satura()
{
    ContadoresBloque c;
    c.ping(1);
    for (int i = 0; i < 300; i++) c.pongError();
    return c.tot.pong_err == 255;
}
static_assert(satura(), "pong_err satura en 255");

// Boton: numero de cambios de SF tras una secuencia (muestras cada 10 ms)
constexpr int pulsa(uint32_t suelto, uint32_t pulsado, uint32_t suelto2, uint32_t pulsado2, uint32_t t0 = 0)
{
    BotonLargo b;
    int n = 0;
    uint32_t t = t0;
    const uint32_t d[4] = { suelto, pulsado, suelto2, pulsado2 };
    for (int i = 0; i < 4; i++)
        for (uint32_t k = 0; k < d[i]; k += 10, t += 10)
            if (b.muestra(i % 2 == 1, t)) n++;
    return n;
}
static_assert(pulsa(100, 300, 100, 0) == 0, "un toque no hace nada");
static_assert(pulsa(100, 1990, 100, 0) == 0, "menos de 2 s no hace nada");
static_assert(pulsa(100, 2020, 100, 0) == 1, "2 s: un cambio");
static_assert(pulsa(100, 9000, 100, 0) == 1, "mantenerlo no repite");
static_assert(pulsa(100, 2020, 100, 2020) == 2, "soltar y repetir: dos cambios");
static_assert(pulsa(100, 2020, 10, 2020) == 1, "un rebote al soltar no cuenta como soltar");
static_assert(pulsa(0, 5000, 0, 0) == 0, "pulsado al arrancar: se ignora");
static_assert(pulsa(0, 5000, 100, 2020) == 1, "pulsado al arrancar, soltar y pulsar: un cambio");
static_assert(pulsa(100, 2020, 100, 0, 0xFFFFFC00u) == 1, "desbordamiento de millis()");

#ifdef CONTROL_NEGATIVO
static_assert(pulsa(100, 300, 100, 0) == 1, "CONTROL NEGATIVO: este fallo es el esperado");
#endif
