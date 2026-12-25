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
// Para la tecla WIRES-X del walkie
uint8_t* listenList(size_t& n);                            // lista de reflectores en gzip, copiada (hay que liberarla)
bool listenSaved(const char* host, uint16_t port);         // reflector YSF guardado en la placa
bool listenYsf(std::string& host, uint16_t& port, std::string& name);      // el elegido ahora, si es YSF
bool listenTuneYsf(const char* host, uint16_t port, const char* name); void listenLeaveYsf();
unsigned listenLink(std::string& name);      // canal de la web y su estado (0 parado, 1 conectando, 2 conectado, 3 rechazado)
unsigned listenLinkVer();
uint32_t listenNxdn();      // NXDN ID del dueno, o 0
