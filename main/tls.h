#pragma once
#include "esp_http_server.h"
// Segundo servidor por HTTPS (443): sin el, el navegador no deja usar el microfono.
httpd_handle_t tlsStart();
void tlsRegister(httpd_handle_t h);
