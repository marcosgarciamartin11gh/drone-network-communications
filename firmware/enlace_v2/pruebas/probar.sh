#!/usr/bin/env bash
# Pruebas de la logica de enlace_v2 sin placa. Uso (Git Bash): bash firmware/enlace_v2/pruebas/probar.sh
cd "$(dirname "$0")" || exit 1
CXX="$(ls "$USERPROFILE"/.platformio/packages/toolchain-xtensa-esp32s3/bin/xtensa-esp32s3-elf-g++.exe 2>/dev/null)"
[ -n "$CXX" ] || { echo "no encuentro el compilador del ESP32-S3"; exit 1; }
OP="-std=gnu++17 -Wall -Wextra -fsyntax-only"
"$CXX" $OP logica.cpp || { echo "FALLO: logica.cpp"; exit 1; }
echo "OK: $(( $(grep -c '^static_assert' logica.cpp) - 1 )) static_assert cumplidos"
if "$CXX" $OP -DCONTROL_NEGATIVO logica.cpp 2>/dev/null; then echo "FALLO: el control negativo deberia no compilar"; exit 1; fi
echo "OK: el control negativo no compila, asi que las pruebas detectan fallos"
