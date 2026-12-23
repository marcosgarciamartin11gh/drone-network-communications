/**
 * @file  main_iniciador.cpp
 * @brief enlace_v2, iniciador (N1), controlado por serie desde tools/medir_alcance.py. TFG MASI, UC3M.
 *
 * Un bloque = n PING (con su PONG) + hasta 5 CIERRE a 13 dBm, parando en el primer RESUMEN de ese bloque.
 * No transmite sin una CFG valida, Rx Boosted comprobado y START. Tras END o STOP hace falta otra CFG.
 *
 * Ordenes: ID?  STATUS?  CFG,<bloque>,<sf>,<p_dBm>,<p_resp_dBm>,<n>  START  STOP
 * Salida:  OK,... / ERR,... / EV,... (registro.h) / END,<bloque>,enviados=,pong_ok=,cierre=OK|FALLO,intentos=
 */
#include <Arduino.h>

#if defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT
#error "ARDUINO_USB_CDC_ON_BOOT activo: la Heltec V3 usa CP2102 (UART0); no definirlo"
#endif

#include <esp_timer.h>
#include "board_heltec_v3.h"
#include "duty.h"
#include "ordenes.h"
#include "registro.h"

using namespace enlace;

enum class Estado : uint8_t { IDLE, CONFIGURADO, ESPERA, TX, RX };

static const char *estadoTexto(Estado e)
{
    switch (e) {
    case Estado::IDLE:        return "IDLE";
    case Estado::CONFIGURADO: return "CONFIGURADO";
    case Estado::ESPERA:      return "ESPERA";
    case Estado::TX:          return "TX";
    case Estado::RX:          return "RX";
    }
    return "?";
}

static Estado        estado = Estado::IDLE;
static bool          radioOk = false;
static ConfigBloque  cfg;
static uint32_t      toaUs = 0, esperaMs = 0;
static LimitadorDuty duty;
static char          macStr[18];
static bool          reintentarRx = false;

// Bloque en curso
static bool     enCierre = false;
static uint32_t indice = 0;                 // seq del PING o numero de intento de CIERRE
static uint32_t enviados = 0, pongOk = 0;
static bool     resumenOk = false;
static int64_t  tTxA = 0, tTxB = 0, limiteRx = 0;
// Ultima TX, tambien entre bloques: el margen de 100 ms evita que el respondedor, que contesta siempre un
// poco despues, quede bloqueado por su propio limitador al empezar el bloque siguiente.
static bool     hayTxAnterior = false;
static int64_t  tTxAnterior = 0;
static uint32_t toaAnterior = 0;

static inline int64_t ahoraUs() { return esp_timer_get_time(); }
static inline bool enMarcha() { return estado != Estado::IDLE && estado != Estado::CONFIGURADO; }
static inline const char *tipoTx() { return enCierre ? "CIERRE" : "PING"; }
static inline const char *tipoRx() { return enCierre ? "RESUMEN" : "PONG"; }

static Ev ev(int64_t t, const char *dir, const char *tipo, const char *res)
{
    return evNuevo(t, cfg.bloque, (int32_t)indice, dir, tipo, res);
}

static void siguiente(bool respuestaOk)
{
    radioStandby();
    indice++;
    if (!enCierre) {
        if (respuestaOk) pongOk++;
        if (indice >= cfg.n) {
            enCierre = true;
            indice = 0;
        }
    } else if (respuestaOk || indice >= CIERRE_INTENTOS) {
        resumenOk = respuestaOk;
        char l[96];
        snprintf(l, sizeof(l), "END,%u,enviados=%lu,pong_ok=%lu,cierre=%s,intentos=%lu", (unsigned)cfg.bloque,
                 (unsigned long)enviados, (unsigned long)pongOk, resumenOk ? "OK" : "FALLO", (unsigned long)indice);
        encolar(l);
        // Cada bloque exige una CFG nueva: repetir START reutilizaria el mismo id de bloque y el respondedor
        // acumularia los contadores de los dos.
        estado = Estado::IDLE;
        return;
    }
    estado = Estado::ESPERA;
}

static void transmitir()
{
    const int64_t t = ahoraUs();
    int64_t objetivo = duty.permitidoDesde(SUBBANDA, toaUs);
    if (hayTxAnterior) {
        objetivo = max(objetivo, tTxAnterior + (int64_t)SUBBANDAS[SUBBANDA].factor * toaAnterior +
                                 (int64_t)MARGEN_CICLO_MS * 1000);
    }
    if (t < objetivo) {
        return;
    }
    Paquete p;
    memset(&p, 0, sizeof(p));
    p.tipo    = enCierre ? TIPO_CIERRE : TIPO_PING;
    p.bloque  = cfg.bloque;
    p.seq     = (uint16_t)indice;
    p.pot_dbm = enCierre ? POT_CIERRE_DBM : cfg.pot_resp_dbm;
    uint8_t buf[LEN_B];
    construir(buf, p);
    const ResTx r = radioTransmitir(buf, enCierre ? POT_CIERRE_DBM : cfg.pot_dbm);
    duty.registrar(SUBBANDA, r.t_a_us, toaUs);
    hayTxAnterior = true;
    tTxAnterior = r.t_b_us;
    toaAnterior = toaUs;
    if (r.estado != RADIOLIB_ERR_NONE) {
        radioFinTx();
        char res[24];
        snprintf(res, sizeof(res), "ERR_TX:%d", (int)r.estado);
        evEncolar('I', ev(r.t_b_us, "TX", tipoTx(), res));
        siguiente(false);
        return;
    }
    tTxA = r.t_a_us;
    tTxB = r.t_b_us;
    estado = Estado::TX;
}

static void escuchar()
{
    const int16_t st = radioEscuchar();
    reintentarRx = (st != RADIOLIB_ERR_NONE);
    if (reintentarRx) {
        char r[24];
        snprintf(r, sizeof(r), "ERR_RX:%d", (int)st);
        evEncolar('I', ev(ahoraUs(), "RX", tipoRx(), r));
    }
}

static void finTx(int64_t tIrq)
{
    radioFinTx();
    escuchar();                                 // ventana critica: a RX cuanto antes
    const int64_t tOn = ahoraUs();
    const uint32_t toaMed = (uint32_t)(tIrq - tTxB);
    duty.corregirToa(SUBBANDA, toaMed);
    if (!enCierre) enviados++;
    Ev e = ev(tIrq, "TX", tipoTx(), "OK");
    e.hayPot = true;
    e.pot    = enCierre ? POT_CIERRE_DBM : cfg.pot_dbm;
    e.toaMed = toaMed;
    e.toaTeo = toaUs;
    e.prep   = tTxB - tTxA;
    e.rxon   = tOn - tIrq;
    e.len    = LEN_B;
    evEncolar('I', e);
    limiteRx = tIrq + (int64_t)esperaMs * 1000;
    estado = Estado::RX;
}

// Devuelve true si el paquete recibido cierra el intercambio (respuesta buena o con error de CRC).
static bool recibir(int64_t tIrq)
{
    const uint32_t irq = radioIrq();
    if (!(irq & RADIOLIB_SX126X_IRQ_RX_DONE)) {
        char r[24];
        if (irq & RADIOLIB_SX126X_IRQ_HEADER_ERR) {
            snprintf(r, sizeof(r), "ERR_RX:HDR");
        } else {
            snprintf(r, sizeof(r), "ERR_RX:IRQ_%04lX", (unsigned long)irq);
        }
        evEncolar('I', ev(tIrq, "RX", tipoRx(), r));
        return false;
    }
    const Rx r = radioLeer();
    if (r.estado == RADIOLIB_ERR_CRC_MISMATCH) {
        Ev e = ev(tIrq, "RX", tipoRx(), "CRC");
        e.med = &r.med;
        e.len = (int32_t)r.len;
        evEncolar('I', e);
        siguiente(false);
        return true;
    }
    if (r.estado != RADIOLIB_ERR_NONE) {
        char res[24];
        snprintf(res, sizeof(res), "ERR_RX:%d", (int)r.estado);
        evEncolar('I', ev(tIrq, "RX", tipoRx(), res));
        return false;
    }
    const char *motivo = nullptr;
    if (r.decod != Decod::OK)                                        motivo = decodTexto(r.decod);
    else if (r.paq.tipo != (enCierre ? TIPO_RESUMEN : TIPO_PONG))    motivo = "tipo";
    else if (r.paq.bloque != cfg.bloque)                             motivo = "bloque";
    else if (r.paq.seq != (uint16_t)indice)                          motivo = "seq";
    if (motivo != nullptr) {                    // de otro bloque, tardio o de otro equipo: se descarta
        char res[24];
        snprintf(res, sizeof(res), "AJENO:%s", motivo);
        Ev e = evNuevo(tIrq, cfg.bloque, -1, "RX", "?", res);
        e.med = &r.med;
        e.len = (int32_t)r.len;
        evEncolar('I', e);
        return false;
    }
    Ev e = ev(tIrq, "RX", tipoRx(), "OK");
    e.med    = &r.med;
    e.resp   = &r.paq;
    e.hayPot = true;
    e.pot    = r.paq.pot_dbm;
    e.rtt    = tIrq - tTxB;
    e.len    = (int32_t)r.len;
    evEncolar('I', e);
    siguiente(true);
    return true;
}

static void pasoRadio()
{
    int64_t tIrq = 0;
    switch (estado) {
    case Estado::ESPERA:
        transmitir();
        break;
    case Estado::TX:
        if (radioTomarIrq(tIrq)) {
            finTx(tIrq);
        } else if (ahoraUs() - tTxB > (int64_t)VIGILANTE_TX_MS * 1000 + 5LL * toaUs) {
            radioFinTx();
            evEncolar('I', ev(ahoraUs(), "TX", tipoTx(), "ERR_TX:VIGILANTE"));
            siguiente(false);
        }
        break;
    case Estado::RX:
        if (reintentarRx) {
            escuchar();
        }
        if (radioTomarIrq(tIrq)) {
            if (recibir(tIrq)) {
                return;
            }
            escuchar();                         // seguir esperando la respuesta
        }
        if (ahoraUs() > limiteRx) {
            evEncolar('I', ev(limiteRx, "RX", tipoRx(), "TIMEOUT"));
            siguiente(false);
        }
        break;
    default:
        break;
    }
}

// ---------------------------------------------------------------------------------------------
// Ordenes
// ---------------------------------------------------------------------------------------------
static void ordenCfg(char *args)
{
    if (!radioOk) {
        Serial.println("ERR,CFG,E_RADIO,radio no valida al arrancar: no se acepta ninguna CFG");
        return;
    }
    if (enMarcha()) {
        Serial.println("ERR,CFG,E_ESTADO,bloque en marcha: enviar STOP antes");
        return;
    }
    ConfigBloque nueva;
    char err[120];
    if (!parsearCfg(args, nueva, err, sizeof(err))) {
        Serial.printf("ERR,CFG,%s\n", err);
        return;
    }
    estado = Estado::IDLE;
    const int16_t st = radioFijarSf(nueva.sf);
    const uint8_t gan = radioLeerRxGain();
    if (st != RADIOLIB_ERR_NONE || gan != RXGAIN_BOOSTED) {
        Serial.printf("ERR,CFG,E_RADIO,codigo %d, RXGAIN 0x%02X (se esperaba 0x96): sin TX\n", (int)st, (unsigned)gan);
        return;
    }
    cfg = nueva;
    toaUs = radioToaUs();
    esperaMs = GUARDA_MS + T_PREP_MS + (toaUs + 999UL) / 1000UL + MARGEN_PONG_MS + (toaUs + 9999UL) / 10000UL;
    estado = Estado::CONFIGURADO;
    Serial.printf("OK,CFG,%u,sf=%u,p=%d,p_resp=%d,n=%lu,toa_us=%lu,espera_ms=%lu,rxgain=0x%02X\n", (unsigned)cfg.bloque,
                  (unsigned)cfg.sf, (int)cfg.pot_dbm, (int)cfg.pot_resp_dbm, (unsigned long)cfg.n,
                  (unsigned long)toaUs, (unsigned long)esperaMs, (unsigned)gan);
}

static void ordenStart()
{
    if (estado != Estado::CONFIGURADO) {
        Serial.printf("ERR,START,E_ESTADO,estado %s: hace falta una CFG valida y ningun bloque en marcha\n", estadoTexto(estado));
        return;
    }
    Serial.printf("OK,START,%u\n", (unsigned)cfg.bloque);
    Serial.printf("[EU868] rol=I bloque=%u f=%lu.%03lu MHz P=%d dBm (cierre %d dBm) BW=%u kHz SF%u CR4/%u pre%u CRC on "
                  "sync=0x%02X | subbanda=%s dc<=%s | L=%u B ToA=%lu us | factor=%u periodo min=%lu ms\n",
                  (unsigned)cfg.bloque, (unsigned long)(F_KHZ / 1000), (unsigned long)(F_KHZ % 1000), (int)cfg.pot_dbm,
                  (int)POT_CIERRE_DBM, (unsigned)BW_KHZ, (unsigned)cfg.sf, (unsigned)CR_DEN, (unsigned)PREAMBULO,
                  (unsigned)SYNC_WORD, SUBBANDAS[SUBBANDA].nombre, SUBBANDAS[SUBBANDA].dc, (unsigned)LEN_B,
                  (unsigned long)toaUs, (unsigned)SUBBANDAS[SUBBANDA].factor,
                  (unsigned long)((SUBBANDAS[SUBBANDA].factor * toaUs + 999UL) / 1000UL));
    enCierre = false;
    resumenOk = false;
    indice = enviados = pongOk = 0;
    reintentarRx = false;
    estado = Estado::ESPERA;
}

static void ordenSerie(char *l)
{
    if (strcmp(l, "ID?") == 0) {
        Serial.printf("#ID,mac=%s,fw=enlace_v2,rol=iniciador\n", macStr);
    } else if (strcmp(l, "STATUS?") == 0) {
        Serial.printf("#STATUS,estado=%s,radio=%s,rxgain=0x%02X\n", estadoTexto(estado), radioOk ? "OK" : "ERROR",
                      (unsigned)radioLeerRxGain());
    } else if (strncmp(l, "CFG,", 4) == 0) {
        ordenCfg(l + 4);
    } else if (strcmp(l, "START") == 0) {
        ordenStart();
    } else if (strcmp(l, "STOP") == 0) {
        radioStandby();
        estado = Estado::IDLE;                  // hace falta otra CFG
        Serial.println("OK,STOP");
    } else {
        Serial.println("ERR,?,E_CMD,ordenes: ID? STATUS? CFG,<bloque>,<sf>,<p_dBm>,<p_resp_dBm>,<n> START STOP");
    }
}

void setup()
{
    boardInit();
    uint8_t mac[6];
    esp_efuse_mac_get_default(mac);
    snprintf(macStr, sizeof(macStr), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    const InicioRadio ir = radioIniciar(SF_A);
    radioImprimirInicio(ir);
    radioOk = ir.ok();
    duty.iniciar(ahoraUs());
    Serial.println("#enlace_v2 iniciador listo: radio en standby, sin TX hasta recibir una CFG valida y START");
}

void loop()
{
    pasoRadio();
    if (estado != Estado::TX) {                 // no retrasar el paso a RX escribiendo por serie
        vaciarUna();
        char *l = nullptr;
        if (leerLinea(l)) {
            ordenSerie(l);
        }
    }
}
