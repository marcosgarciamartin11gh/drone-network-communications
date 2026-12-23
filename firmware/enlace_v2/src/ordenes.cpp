/**
 * @file  ordenes.cpp
 * @brief Validacion de CFG (ver ordenes.h). Nada de lo que no pase por aqui llega a la radio.
 */
#include "ordenes.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace enlace {

bool parsearCfg(char *args, ConfigBloque &c, char *err, size_t errLen)
{
    static constexpr int N = 5;
    static const char *const NOMBRES[N] = { "bloque", "sf", "p_dbm", "p_resp_dbm", "n" };
    long v[N] = { 0 };
    int k = 0;
    for (char *p = args; p != nullptr; k++) {
        char *coma = strchr(p, ',');
        if (coma != nullptr) {
            *coma = '\0';
        }
        if (k < N) {
            char *fin = nullptr;
            errno = 0;
            v[k] = strtol(p, &fin, 10);
            if (errno != 0 || fin == p || *fin != '\0') {
                snprintf(err, errLen, "E_FMT,el campo %s no es un entero: '%s'", NOMBRES[k], p);
                return false;
            }
        }
        p = (coma != nullptr) ? coma + 1 : nullptr;
    }
    if (k != N) {
        snprintf(err, errLen, "E_FMT,se esperaban %d campos (bloque,sf,p_dbm,p_resp_dbm,n) y hay %d", N, k);
        return false;
    }
    if (v[0] < 0 || v[0] > 65535) {
        snprintf(err, errLen, "E_FMT,bloque=%ld fuera de [0, 65535]", v[0]);
        return false;
    }
    if (!sfValido(v[1])) {
        snprintf(err, errLen, "E_SF,SF%ld no permitido: solo SF%d o SF%d", v[1], (int)SF_A, (int)SF_B);
        return false;
    }
    if (!potValida(v[2]) || !potValida(v[3])) {
        snprintf(err, errLen, "E_POT,potencia %ld o %ld dBm fuera de [%d, %d]", v[2], v[3], (int)POT_MIN_DBM, (int)POT_MAX_DBM);
        return false;
    }
    if (v[4] < 1 || v[4] > (long)N_MAX) {
        snprintf(err, errLen, "E_N,n=%ld fuera de [1, %lu]", v[4], (unsigned long)N_MAX);
        return false;
    }
    c.bloque       = (uint16_t)v[0];
    c.sf           = (uint8_t)v[1];
    c.pot_dbm      = (int8_t)v[2];
    c.pot_resp_dbm = (int8_t)v[3];
    c.n            = (uint32_t)v[4];
    return true;
}

}  // namespace enlace
