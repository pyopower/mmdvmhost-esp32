#pragma once
#include <string>
#include "esp_http_server.h"
void netStart();
const char* netNs();                       // espacio de ajustes en NVS (otro en el modo de prueba)
bool netOwned();                           // false = recien estrenada: solo asistente
std::string netCall();
const char* netAdminKey();                 // clave de la placa: WiFi propia y ajustes
bool netAuth(httpd_req_t* r);              // false = ya ha respondido 401/403
bool netUp(); bool netConfigured();
void netRegister(httpd_handle_t h);
void netDns();      // antes de resolver un nombre: DNS de reserva
