#pragma once
#include "esp_http_server.h"
#include <cstdint>
// Busca en la web: la placa entra en DAPNET como transmisor y guarda solo los mensajes para los numeros (RIC) del dueno.
// No emite nada ni hace falta modem. DAPNET manda por aqui los de toda la zona: los ajenos se confirman y se olvidan.
void buscaInit();
void buscaRegister(httpd_handle_t h);
int32_t buscaRev();      // cambia cuando cambian los mensajes; -1 = sin configurar
