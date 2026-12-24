#pragma once
#include "esp_http_server.h"
// Modem MMDVM de verdad: sus ajustes y el fichero con el que arranca MMDVMHost.
bool modemOn();                            // hay modem configurado: las redes se unen a la radio
void modemInit();
const char* modemIni();                    // escribe el .ini si hace falta y dice cual usar
void modemRegister(httpd_handle_t h);
