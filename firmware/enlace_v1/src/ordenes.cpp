/**
 * @file  ordenes.cpp
 * @brief Validacion de CFG (ver ordenes.h). Limites en config_enlace.h.
 */
#include "ordenes.h"
#include "config_enlace.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

namespace enlace {

static constexpr int N_CAMPOS = 11;
static const char *const NOMBRES[N_CAMPOS] = {
    "id", "rol", "f_khz", "bw_khz", "sf", "cr", "p_dbm", "L", "N", "gap_ms", "guarda_ms"
};

// Entero decimal completo (sin espacios ni restos). false si el campo esta vacio o no es un numero.
static bool entero(const char *s, long &v)
{
    if (s == nullptr || *s == '\0') {
        return false;
    }
    char *fin = nullptr;
    errno = 0;
    v = strtol(s, &fin, 10);
    return errno == 0 && fin != s && *fin == '\0';
}

static bool fallo(ErrorCfg &e, const char *codigo, const char *texto)
{
    e.codigo = codigo;
    strncpy(e.texto, texto, sizeof(e.texto) - 1);
    e.texto[sizeof(e.texto) - 1] = '\0';
    return false;
}

bool parsearCfg(char *args, ConfigEnlace &c, ErrorCfg &e)
{
    char msg[sizeof(e.texto)];
    strcpy(e.id_txt, "?");

    // Separar por comas sin saltar campos vacios
    char *tok[N_CAMPOS] = { nullptr };
    int n = 0;
    char *p = args;
    while (p != nullptr && n <= N_CAMPOS) {
        char *coma = strchr(p, ',');
        if (coma != nullptr) {
            *coma = '\0';
        }
        if (n < N_CAMPOS) {
            tok[n] = p;
        }
        n++;
        p = (coma != nullptr) ? coma + 1 : nullptr;
    }
    if (tok[0] != nullptr) {
        strncpy(e.id_txt, tok[0], sizeof(e.id_txt) - 1);
        e.id_txt[sizeof(e.id_txt) - 1] = '\0';
    }
    if (n != N_CAMPOS) {
        snprintf(msg, sizeof(msg), "se esperaban %d campos (id,rol,f_khz,bw_khz,sf,cr,p_dbm,L,N,gap_ms,guarda_ms) y hay %d",
                 N_CAMPOS, n);
        return fallo(e, "E_FMT", msg);
    }

    long v[N_CAMPOS] = { 0 };
    for (int i = 0; i < N_CAMPOS; i++) {
        if (i == 1) {
            continue;   // rol: texto
        }
        if (!entero(tok[i], v[i])) {
            snprintf(msg, sizeof(msg), "el campo %s no es un entero: '%s'", NOMBRES[i], tok[i]);
            return fallo(e, "E_FMT", msg);
        }
    }

    if (v[0] < 0 || v[0] > 255) {
        snprintf(msg, sizeof(msg), "id=%ld fuera de [0, 255]", v[0]);
        return fallo(e, "E_FMT", msg);
    }
    if (strcmp(tok[1], "I") != 0 && strcmp(tok[1], "R") != 0) {
        snprintf(msg, sizeof(msg), "rol '%s' no valido: I (iniciador) o R (respondedor)", tok[1]);
        return fallo(e, "E_ROL", msg);
    }

    // Par (frecuencia, BW): lista blanca en kHz enteros (D-FW3)
    int par = -1;
    for (size_t i = 0; i < N_PARES; i++) {
        if ((long)LISTA_BLANCA[i].f_khz == v[2] && (long)LISTA_BLANCA[i].bw_khz == v[3]) {
            par = (int)i;
            break;
        }
    }
    if (par < 0) {
        snprintf(msg, sizeof(msg), "par f=%ld kHz BW=%ld kHz no permitido; lista blanca: "
                 "869525/125, 868100/125, 868300/125, 868500/125, 868300/250", v[2], v[3]);
        return fallo(e, "E_FBW", msg);
    }
    if (v[6] < POT_MIN_DBM || v[6] > POT_MAX_DBM) {
        snprintf(msg, sizeof(msg), "potencia %ld dBm fuera de [%d, %d] dBm", v[6], (int)POT_MIN_DBM, (int)POT_MAX_DBM);
        return fallo(e, "E_POT", msg);
    }
    if (v[4] < SF_MIN || v[4] > SF_MAX) {
        snprintf(msg, sizeof(msg), "SF%ld fuera de [SF%d, SF%d]", v[4], (int)SF_MIN, (int)SF_MAX);
        return fallo(e, "E_SF", msg);
    }
    if (v[5] < CR_MIN || v[5] > CR_MAX) {
        snprintf(msg, sizeof(msg), "CR 4/%ld fuera de [4/%d, 4/%d]", v[5], (int)CR_MIN, (int)CR_MAX);
        return fallo(e, "E_CR", msg);
    }
    if (v[7] < CABECERA_B || v[7] > LEN_MAX) {
        snprintf(msg, sizeof(msg), "L=%ld B fuera de [%d, %d] B (la cabecera ocupa %d B)",
                 v[7], (int)CABECERA_B, (int)LEN_MAX, (int)CABECERA_B);
        return fallo(e, "E_LEN", msg);
    }
    if (v[8] < 1 || v[8] > (long)N_MAX) {
        snprintf(msg, sizeof(msg), "N=%ld fuera de [1, %lu]", v[8], (unsigned long)N_MAX);
        return fallo(e, "E_N", msg);
    }
    if (v[9] < 0 || v[9] > (long)GAP_MAX_MS) {
        snprintf(msg, sizeof(msg), "gap_ms=%ld fuera de [0, %lu]", v[9], (unsigned long)GAP_MAX_MS);
        return fallo(e, "E_FMT", msg);
    }
    if (v[10] < 0 || v[10] > (long)GUARDA_MAX_MS) {
        snprintf(msg, sizeof(msg), "guarda_ms=%ld fuera de [0, %lu]", v[10], (unsigned long)GUARDA_MAX_MS);
        return fallo(e, "E_FMT", msg);
    }

    c.id        = (uint8_t)v[0];
    c.rol       = tok[1][0];
    c.f_khz     = (uint32_t)v[2];
    c.bw_khz    = (uint16_t)v[3];
    c.sf        = (uint8_t)v[4];
    c.cr        = (uint8_t)v[5];
    c.pot_dbm   = (int8_t)v[6];
    c.len       = (uint16_t)v[7];
    c.n         = (uint32_t)v[8];
    c.gap_ms    = (uint32_t)v[9];
    c.guarda_ms = (uint32_t)v[10];
    c.subbanda  = LISTA_BLANCA[par].subbanda;
    e.codigo = nullptr;
    e.texto[0] = '\0';
    return true;
}

}  // namespace enlace
