#pragma once
#include "esp_http_server.h"
// Mensajes a buscas por DAPNET (hampager.de) con la cuenta del dueno. Solo envia; no hace falta modem.
void dapnetInit(); bool dapnetOn();      // hay cuenta guardada
void dapnetRegister(httpd_handle_t h);
