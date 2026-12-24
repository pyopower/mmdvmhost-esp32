#!/bin/bash
# Compila el firmware con Docker. Resultado: build/mmdvmhost-esp32.bin (actualizar) y build/mmdvmhost-esp32-completo.bin (grabar por USB desde 0x0).
set -e; cd "$(dirname "$0")"
mkdir -p build/cache
docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -v "$PWD/build/cache:/opt/esp/root_managed_components" -v "$PWD:/p" -w /p espressif/idf:v5.5.7 sh -c 'idf.py build && idf.py merge-bin -o mmdvmhost-esp32-completo.bin'
