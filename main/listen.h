#pragma once
#include "esp_http_server.h"
#include <cstdint>
#include <string>
// Escucha de redes sin modem: una red cada vez, y la voz codificada va al navegador.
void listenInit();
void listenStart(httpd_handle_t h);
void listenRadio();      // con modem: las redes DMR del walkie
void listenPrefixes();   // reparto de prefijos la primera vez
void listenOwner(std::string& call, uint32_t& id);
struct cJSON; bool listenSet(const cJSON* red, int i);      // guarda una red (mismos campos que /api/nets)
uint32_t listenNxdn();      // NXDN ID del dueno, o 0
