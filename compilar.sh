#!/bin/bash
# Compila el firmware con Docker. "compilar.sh" hace el de las placas R2 (Super Mini) y "compilar.sh r8" el de las R8.
# Con "usb" detras (compilar.sh usb, compilar.sh r8 usb) se incluye el modem por USB.
# Resultado, en build/, build-r8/, build-usb/ o build-r8-usb/: NOMBRE.bin (actualizar) y NOMBRE-completo.bin (grabar por USB desde 0x0).
set -e; cd "$(dirname "$0")"
R=; U=; for a in "$@"; do case $a in r8) R=-r8;; usb) U=-usb;; *) echo "Uso: $0 [r8] [usb]"; exit 1;; esac; done; V=$R$U
B=build$V; N=mmdvmhost-esp32$V; D=sdkconfig.defaults; [ -z "$R" ] || D="$D;sdkconfig.octal"; [ -z "$U" ] || D="$D;sdkconfig.usb"
mkdir -p $B/cache
docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -v "$PWD/$B/cache:/opt/esp/root_managed_components" -v "$PWD:/p" -w /p espressif/idf:v5.5.7 sh -c "idf.py -B $B -D SDKCONFIG=$B/sdkconfig -D 'SDKCONFIG_DEFAULTS=$D' build && idf.py -B $B -D SDKCONFIG=$B/sdkconfig merge-bin -o $N-completo.bin"
[ -z "$V" ] || cp $B/mmdvmhost-esp32.bin $B/$N.bin
