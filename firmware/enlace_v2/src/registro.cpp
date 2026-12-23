/**
 * @file  registro.cpp
 * @brief Cola de lineas y formato de los eventos (ver registro.h). Adaptado de enlace_v1/src/main.cpp.
 */
#include "registro.h"
#include <Arduino.h>
#include <stdarg.h>

namespace enlace {

static constexpr uint8_t COLA_N = 16;
static constexpr size_t  COLA_L = 240;
static char     cola[COLA_N][COLA_L];
static uint8_t  colaIni = 0, colaNum = 0;
static uint32_t colaPerdidas = 0;

void encolar(const char *s)
{
    if (colaNum == COLA_N) {
        colaPerdidas++;
        return;
    }
    char *d = cola[(colaIni + colaNum) % COLA_N];
    strncpy(d, s, COLA_L - 1);
    d[COLA_L - 1] = '\0';
    colaNum++;
}

void vaciarUna()
{
    if (colaNum > 0) {
        Serial.println(cola[colaIni]);
        colaIni = (colaIni + 1) % COLA_N;
        colaNum--;
    } else if (colaPerdidas > 0) {
        Serial.printf("#AVISO cola de eventos llena: %lu lineas perdidas\n", (unsigned long)colaPerdidas);
        colaPerdidas = 0;
    }
}

Ev evNuevo(int64_t t, int32_t bloque, int32_t seq, const char *dir, const char *tipo, const char *res)
{
    Ev e;
    memset(&e, 0, sizeof(e));
    e.t_us = t;
    e.bloque = bloque;
    e.seq = seq;
    e.dir = dir;
    e.tipo = tipo;
    strncpy(e.res, res, sizeof(e.res) - 1);
    e.toaMed = e.toaTeo = e.prep = e.rtt = e.turn = e.rxon = VACIO;
    e.len = -1;
    return e;
}

static void __attribute__((format(printf, 3, 4))) anadir(char *l, size_t &n, const char *fmt, ...)
{
    if (n >= COLA_L - 1) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(l + n, COLA_L - n, fmt, ap);
    va_end(ap);
    if (k > 0) {
        n = min(n + (size_t)k, COLA_L - 1);
    }
}

static void entero(char *l, size_t &n, int64_t v)
{
    if (v == VACIO) {
        anadir(l, n, ",");
    } else {
        anadir(l, n, ",%ld", (long)v);
    }
}

static void medidas(char *l, size_t &n, const Medidas *m)
{
    if (m == nullptr) {
        anadir(l, n, ",,,");
    } else {    // sin perdida: pasos de 0,5 dBm y 0,25 dB
        anadir(l, n, ",%.1f,%.2f,%.1f", -m->rssi_raw / 2.0, m->snr_raw / 4.0, -m->sig_raw / 2.0);
    }
}

void evEncolar(char rol, const Ev &e)
{
    char l[COLA_L];
    size_t n = 0;
    anadir(l, n, "EV,%lu,%c", (unsigned long)(e.t_us / 1000), rol);
    entero(l, n, e.bloque);
    entero(l, n, e.seq);
    anadir(l, n, ",%s,%s,%s", e.dir, e.tipo, e.res);
    medidas(l, n, e.med);
    medidas(l, n, e.resp != nullptr ? &e.resp->med : nullptr);
    if (e.resp != nullptr) {
        const Paquete &p = *e.resp;
        anadir(l, n, ",%u,%u,%u,%u,%u", (unsigned)p.tot.ping_rx, (unsigned)p.tot.pong_duty,
               (unsigned)p.tot.pong_err, (unsigned)p.arranques, (unsigned)p.flags);
    } else {
        anadir(l, n, ",,,,,");
    }
    if (e.hayPot) {
        anadir(l, n, ",%d", (int)e.pot);
    } else {
        anadir(l, n, ",");
    }
    entero(l, n, e.toaMed);
    entero(l, n, e.toaTeo);
    entero(l, n, e.prep);
    entero(l, n, e.rtt);
    entero(l, n, e.turn);
    entero(l, n, e.rxon);
    entero(l, n, e.len);
    encolar(l);
}

bool leerLinea(char *&salida)
{
    static char   linea[120];
    static size_t n = 0;
    static bool   larga = false;
    while (Serial.available() > 0) {
        char ch = (char)Serial.read();
        if (ch == '\r') {
            continue;
        }
        if (ch == '\n') {
            linea[larga ? 0 : n] = '\0';
            const bool hay = larga || n > 0;
            n = 0;
            larga = false;
            if (hay) {
                salida = linea;
                return true;
            }
            continue;
        }
        if (n < sizeof(linea) - 1) {
            linea[n++] = ch;
        } else {
            larga = true;
        }
    }
    return false;
}

}  // namespace enlace
