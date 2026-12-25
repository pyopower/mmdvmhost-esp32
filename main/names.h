#pragma once
#include <string>
#include "esp_http_server.h"
// Indicativo y nombre de un DMR ID o NXDN ID segun radioid.net. No espera: si no lo sabe, lo pregunta aparte y devuelve false.
void namesInit();
bool nameGet(const char* id, bool nxdn, std::string& call, std::string& name);
unsigned namesVersion();                   // cambia con cada nombre nuevo
void namesRegister(httpd_handle_t h);
