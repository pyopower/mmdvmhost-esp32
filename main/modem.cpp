// SPDX-License-Identifier: GPL-2.0-or-later
#include "modem.h"
#include "sdkconfig.h"
#include "net.h"
#include "listen.h"
#include "port.h"
#include "cJSON.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
extern const char ini_a[] asm("_binary_MMDVM_ini_start"), ini_b[] asm("_binary_MMDVM_ini_end");
static const char* RADIO = "/data/radio.ini";
struct Modem { uint8_t ver, on, cc, open, level, tp, rp; uint32_t rx, tx; int32_t orx, otx; char udp[32]; };
static const Modem DEF = {1, 0, 1, 0, 50, 1, 2, 433000000, 433000000, 0, 0, ""};
static Modem s_c = DEF; static uint8_t s_usb, s_scr, s_nxp, s_nxt = 17, s_nxr = 18; static bool s_run;      // s_run: como arranco, hasta el proximo reinicio
#if CONFIG_MMDVM_USB_MODEM
static const bool USB = true;
#else
static const bool USB = false;      // sin USB en el firmware, el modem va siempre por los pines
#endif
#if CONFIG_MMDVM_NEXTION
static const bool NEXTION = true;
#else
static const bool NEXTION = false;
#endif
bool modemOn() { return s_run; }
bool modemDuplex() { return s_run && s_c.rx != s_c.tx; }
void modemInit() { nvs_handle_t h; size_t l = sizeof s_c; if (nvs_open(netNs(), NVS_READONLY, &h) == ESP_OK) { if (nvs_get_blob(h, "modem", &s_c, &l) != ESP_OK || l != sizeof s_c || s_c.ver != 1) s_c = DEF; if (USB && nvs_get_u8(h, "modemusb", &s_usb) != ESP_OK) s_usb = 0; if (NEXTION && nvs_get_u8(h, "nextion", &s_scr) != ESP_OK) s_scr = 0; if (NEXTION) { nvs_get_u8(h, "nxport", &s_nxp); nvs_get_u8(h, "nxtx", &s_nxt); nvs_get_u8(h, "nxrx", &s_nxr); } nvs_close(h); } s_run = s_c.on; }
ModemRf modemRf() { return { uint32_t(s_c.rx), uint32_t(s_c.tx), unsigned(s_c.cc) }; }
// El .ini de fabrica con lo que cambia: seccion, clave y valor.
const char* modemIni() {
	if (!s_run) return "/data/MMDVM.ini";
	std::string call; uint32_t id; listenOwner(call, id); const Modem c = s_c; char pin[24], ip[32] = "", port[8] = ""; if (s_usb) strcpy(pin, "usb"); else snprintf(pin, sizeof pin, "uart1:%u,%u", c.tp, c.rp);
	if (const char* p = strchr(c.udp, ':')) { snprintf(ip, sizeof ip, "%.*s", int(p - c.udp), c.udp); snprintf(port, sizeof port, "%d", atoi(p + 1)); }
	const uint32_t nx = listenNxdn(); auto n = [](long v) { return std::to_string(v); }; std::string self = c.open ? "0" : "1";
	const struct { const char* s; const char* k; std::string v; } R[] = {
		{"General", "Callsign", call.empty() ? "N0CALL" : call}, {"General", "Id", n(id ? id : 1)}, {"General", "Duplex", c.rx != c.tx ? "1" : "0"},
		{"Info", "RXFrequency", n(c.rx)}, {"Info", "TXFrequency", n(c.tx)},
		{"Modem", "Protocol", ip[0] ? "udp" : "uart"}, {"Modem", "UARTPort", pin}, {"Modem", "ModemAddress", ip}, {"Modem", "ModemPort", port}, {"Modem", "LocalAddress", "0.0.0.0"}, {"Modem", "LocalPort", "3335"},
		{"Modem", "RXOffset", n(c.orx)}, {"Modem", "TXOffset", n(c.otx)}, {"Modem", "RFLevel", n(c.level)},
		{"DMR", "Enable", id ? "1" : "0"}, {"DMR", "ColorCode", n(c.cc)}, {"DMR", "SelfOnly", self}, {"DMR", "SFR", "0"}, {"System Fusion", "SelfOnly", self}, {"M17", "SelfOnly", self},
		{"D-Star", "Enable", "1"}, {"D-Star", "SelfOnly", self}, {"P25", "Enable", id || c.open ? "1" : "0"}, {"P25", "SelfOnly", self}, {"P25", "OverrideUIDCheck", "1"}, {"NXDN", "Enable", nx || c.open ? "1" : "0"}, {"NXDN", "Id", n(nx ? nx : 1)}, {"NXDN", "SelfOnly", self}, {"POCSAG", "Enable", "0"} };      // sin red con la que unirlos
	FILE* f = fopen(RADIO, "w"); if (!f) return "/data/MMDVM.ini"; std::string sec;
	for (const char* p = ini_a; p < ini_b;) { const char* e = (const char*)memchr(p, '\n', ini_b - p); if (!e) e = ini_b; std::string l(p, e - p); p = e + 1; while (!l.empty() && (l.back() == '\r' || !l.back())) l.pop_back(); if (l.empty()) continue;
		if (l[0] == '[') { sec = l.substr(1, l.find(']') - 1); fprintf(f, "%s\n", l.c_str()); for (auto& r : R) if (sec == r.s && !r.v.empty()) fprintf(f, "%s=%s\n", r.k, r.v.c_str()); continue; }
		std::string k = l.substr(0, l.find('=')); bool mine = false; for (auto& r : R) mine |= sec == r.s && k == r.k; if (!mine) fprintf(f, "%s\n", l.c_str()); }
	// Nextion: en el puerto de pantalla del modem, en dos pines de la placa o en su USB (solo si el modem no lo ocupa)
	char nx_port[20] = "modem"; if (s_nxp == 1) snprintf(nx_port, sizeof nx_port, "uart2:%u,%u", s_nxt, s_nxr); else if (s_nxp == 2 && USB && !s_usb) strcpy(nx_port, "usb");
	if (s_scr) fprintf(f, "[Nextion]\nPort=%s\nScreenLayout=%u\nBrightness=80\nIdleBrightness=20\nDisplayClock=1\nUTC=1\n", nx_port, s_scr);
	fclose(f); return RADIO;
}
static esp_err_t get(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK; cJSON* j = cJSON_CreateObject(); cJSON_AddBoolToObject(j, "on", s_c.on); cJSON_AddBoolToObject(j, "open", s_c.open); cJSON_AddBoolToObject(j, "usb", s_usb); cJSON_AddBoolToObject(j, "usbok", USB); cJSON_AddNumberToObject(j, "nextion", s_scr); cJSON_AddBoolToObject(j, "nextok", NEXTION); cJSON_AddNumberToObject(j, "nxport", s_nxp); cJSON_AddNumberToObject(j, "nxtx", s_nxt); cJSON_AddNumberToObject(j, "nxrx", s_nxr); cJSON_AddBoolToObject(j, "custom", USB || NEXTION); cJSON_AddStringToObject(j, "udp", s_c.udp); std::string call; uint32_t id; listenOwner(call, id); cJSON_AddNumberToObject(j, "id", id); if (s_run) { Station s = stationGet(); cJSON_AddStringToObject(j, "fw", s.fw); }
	const struct { const char* k; double v; } N[] = {{"rx", double(s_c.rx)}, {"tx", double(s_c.tx)}, {"orx", double(s_c.orx)}, {"otx", double(s_c.otx)}, {"cc", double(s_c.cc)}, {"level", double(s_c.level)}, {"tp", double(s_c.tp)}, {"rp", double(s_c.rp)}}; for (auto& x : N) cJSON_AddNumberToObject(j, x.k, x.v);
	char* s = cJSON_PrintUnformatted(j); cJSON_Delete(j); httpd_resp_set_type(r, "application/json"); httpd_resp_set_hdr(r, "Cache-Control", "no-store"); esp_err_t e = httpd_resp_sendstr(r, s ? s : "{}"); cJSON_free(s); return e;
}
// Solo 144-148 y 430-440 MHz: lo comun a los hotspots y a las bandas de aficionado.
static bool band(double f) { return (f >= 144e6 && f <= 148e6) || (f >= 430e6 && f <= 440e6); }
static bool pinOk(double p) { return (p >= 1 && p <= 18) || p == 21; }      // libres en cualquier ESP32-S3: ni memoria, ni USB, ni arranque
static esp_err_t set(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK; char b[384]; int n = 0; if (r->content_len >= sizeof b) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Demasiado largo");
	while (n < (int)r->content_len) { int k = httpd_req_recv(r, b + n, r->content_len - n); if (k <= 0) return ESP_FAIL; n += k; } b[n] = 0;
	cJSON* j = cJSON_Parse(b); Modem c = s_c; auto num = [&](const char* k, double d) { const cJSON* v = cJSON_GetObjectItem(j, k); return cJSON_IsNumber(v) && std::isfinite(v->valuedouble) ? v->valuedouble : d; };
	double rx = num("rx", c.rx), tx = num("tx", c.tx), orx = num("orx", c.orx), otx = num("otx", c.otx), cc = num("cc", c.cc), lv = num("level", c.level), tp = num("tp", c.tp), rp = num("rp", c.rp); const cJSON *on = cJSON_GetObjectItem(j, "on"), *op = cJSON_GetObjectItem(j, "open"), *us = cJSON_GetObjectItem(j, "usb"), *sc = cJSON_GetObjectItem(j, "nextion"); const uint8_t scr = cJSON_IsNumber(sc) && sc->valueint >= 0 && sc->valueint <= 4 ? sc->valueint : s_scr; const uint8_t usb = USB && cJSON_IsBool(us) ? cJSON_IsTrue(us) : s_usb; const char* u = cJSON_GetStringValue(cJSON_GetObjectItem(j, "udp")); std::string call; uint32_t id; listenOwner(call, id);
	const double nxp = num("nxport", s_nxp), nxt = num("nxtx", s_nxt), nxr = num("nxrx", s_nxr); const bool nxpins = scr && nxp == 1, musb = cJSON_IsBool(on) && !cJSON_IsTrue(on) ? false : usb;
	const char* no = !j ? "Datos no validos" : !band(rx) || !band(tx) ? "La frecuencia debe estar entre 144 y 148 o entre 430 y 440 MHz" : cc < 0 || cc > 15 ? "El código de color va de 0 a 15" : fabs(orx) > 5000 || fabs(otx) > 5000 ? "La corrección no puede pasar de 5000 Hz" : lv < 1 || lv > 100 ? "La potencia va de 1 a 100" : !pinOk(tp) || !pinOk(rp) || tp == rp ? "Pines no válidos: del 1 al 18 o el 21, y distintos" : nxp != 0 && nxp != 1 && nxp != 2 ? "Datos no validos" : scr && nxp == 2 && (!USB || usb) ? "Con el módem por USB, la Nextion no puede ir por USB" : nxpins && (!pinOk(nxt) || !pinOk(nxr) || nxt == nxr) ? "Pines no válidos: del 1 al 18 o el 21, y distintos" : nxpins && !musb && (nxt == tp || nxt == rp || nxr == tp || nxr == rp) ? "La Nextion y el módem no pueden usar los mismos pines" : cJSON_IsTrue(on) && call.empty() ? "Falta tu indicativo" : nullptr;
	if (!no && u && *u) { unsigned a[5]; char x; if (strlen(u) >= sizeof c.udp || sscanf(u, "%u.%u.%u.%u:%u%c", a, a + 1, a + 2, a + 3, a + 4, &x) != 5 || a[0] > 255 || a[1] > 255 || a[2] > 255 || a[3] > 255 || !a[4] || a[4] > 65535) no = "Datos no validos"; }
	if (!no) { if (cJSON_IsBool(on)) c.on = cJSON_IsTrue(on); if (cJSON_IsBool(op)) c.open = cJSON_IsTrue(op); if (u) { memset(c.udp, 0, sizeof c.udp); strlcpy(c.udp, u, sizeof c.udp); } c.rx = rx; c.tx = tx; c.orx = orx; c.otx = otx; c.cc = cc; c.level = lv; c.tp = tp; c.rp = rp; }
	cJSON_Delete(j); if (no) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, no);
	nvs_handle_t h; esp_err_t e = nvs_open(netNs(), NVS_READWRITE, &h); if (e == ESP_OK) { e = nvs_set_blob(h, "modem", &c, sizeof c); if (e == ESP_OK) e = nvs_set_u8(h, "modemusb", usb); if (e == ESP_OK) e = nvs_set_u8(h, "nextion", scr); if (e == ESP_OK) e = nvs_set_u8(h, "nxport", uint8_t(nxp)); if (e == ESP_OK && nxpins) e = nvs_set_u8(h, "nxtx", uint8_t(nxt)); if (e == ESP_OK && nxpins) e = nvs_set_u8(h, "nxrx", uint8_t(nxr)); if (e == ESP_OK) e = nvs_commit(h); nvs_close(h); }
	if (e != ESP_OK) return httpd_resp_send_err(r, HTTPD_500_INTERNAL_SERVER_ERROR, "No se pudo guardar; prueba otra vez"); if (c.on) listenPrefixes(); httpd_resp_sendstr(r, "ok"); vTaskDelay(pdMS_TO_TICKS(500)); esp_restart(); return ESP_OK;
}
void modemRegister(httpd_handle_t h) { const httpd_uri_t u[] = {{"/api/modem", HTTP_GET, get, nullptr}, {"/api/modem", HTTP_POST, set, nullptr}}; for (auto& x : u) httpd_register_uri_handler(h, &x); }
