#!/bin/bash
# Rehace main/voz.js.gz y main/voz.wasm.gz (solo si cambias web/voz.js o web/voz/). Necesita git y Docker.
set -e; cd "$(dirname "$0")"; mkdir -p trabajo
[ -d trabajo/mbelib-neo ] || git clone -q https://github.com/arancormonk/mbelib-neo.git trabajo/mbelib-neo
git -C trabajo/mbelib-neo checkout -q c1ba39a4bcf4be99d7a55426072c521f45801d16   # v2.6.12
docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -e EM_CACHE=/tmp/emc -v "$PWD:/p" -w /p emscripten/emsdk:latest bash -ec '
 emcmake cmake -S trabajo/mbelib-neo -B trabajo/b -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS=-Os -DBUILD_TESTING=OFF -DMBELIB_BUILD_TESTS=OFF -DMBELIB_WARNINGS_AS_ERRORS=OFF -DMBELIB_BUILD_EXAMPLES=OFF
 cmake --build trabajo/b -j"$(nproc)"; A=$(find trabajo/b -name "libmbe-neo*.a" | head -1)
 em++ -Os -flto -w -std=c++17 -fno-exceptions -fno-rtti -Ivoz -Ivoz/ysf -Itrabajo/mbelib-neo/include -Itrabajo/b/include voz/*.cpp voz/ysf/{YSFPayload,YSFFICH,YSFConvolution,CRC,Golay24128,Utils}.cpp voz/c2/*.cpp $A -sSTANDALONE_WASM --no-entry -sINITIAL_MEMORY=4MB -sSTACK_SIZE=262144 -sEXPORTED_FUNCTIONS=_v_in,_v_pcm,_v_err,_v_reset,_v_decode,_v_mic,_v_out,_v_ereset,_v_encode,_v_call,_v_ysfend -o voz.wasm'
gzip -9nc voz.wasm > ../main/voz.wasm.gz; gzip -9nc voz.js > ../main/voz.js.gz; gzip -9nc i18n.js > ../main/i18n.js.gz; for x in config escuchar asistente; do gzip -9nc $x.html > ../main/$x.html.gz; done; ls -l ../main/voz.*.gz
