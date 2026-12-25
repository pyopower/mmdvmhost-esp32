// SPDX-License-Identifier: GPL-2.0-or-later
#include "busca.h"
#include "net.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
static const char HOST[] = "dapnet.afu.rwth-aachen.de"; static const uint16_t PORT = 43434;
struct Cfg { char tx[24], key[64], host[64]; uint16_t port; uint32_t ric[4]; };      // host vacio = DAPNET
struct Msg { uint32_t t, ric; char x[84]; };
struct Box { uint32_t n; Msg m[10]; };                                                  // el mas nuevo primero
enum { OFF, JOINING, ON, REFUSED, DOWN };
static std::mutex s_m; static Cfg s_c; static Box s_b; static int s_st; static std::string s_why; static bool s_task; static std::atomic<uint32_t> s_gen, s_rev;
static void save(const char* k, const void* p, size_t n) { nvs_handle_t h; if (nvs_open(netNs(), NVS_READWRITE, &h) != ESP_OK) return; if (nvs_set_blob(h, k, p, n) == ESP_OK) nvs_commit(h); nvs_close(h); }
static void state(uint32_t g, int st, const char* why = "") { std::lock_guard<std::mutex> l(s_m); if (g == s_gen) { s_st = st; s_why = why; } }
static bool put(int s, const std::string& t) { return send(s, t.data(), t.size(), 0) == int(t.size()); }

// "#04 6:1:1FBF3:3:texto": tipo, velocidad, RIC en hexadecimal, funcion. Se contesta con el numero siguiente.
static bool page(int s, const Cfg& c, char* l) {
	char* e; unsigned id = strtoul(l + 1, &e, 16); bool ok = *e == ' '; uint32_t ric = 0; if (ok) { strtoul(e + 1, &e, 10); ok = *e == ':'; } if (ok) { strtoul(e + 1, &e, 10); ok = *e == ':'; } if (ok) { ric = strtoul(e + 1, &e, 16); ok = *e == ':'; } if (ok) { strtoul(e + 1, &e, 10); ok = *e == ':'; }
	char r[12]; snprintf(r, sizeof r, "#%02X %c\r\n", (id + 1) & 255, ok ? '+' : '-');
	bool mine = false; for (uint32_t x : c.ric) mine |= x && x == ric;
	if (ok && mine) {
		Msg m = {}; time_t t = time(nullptr); m.t = t > 1700000000 ? t : 0; m.ric = ric; strlcpy(m.x, e + 1, sizeof m.x); for (char* p = m.x; *p; p++) if (*p < 32 || *p > 126) *p = '?';
		static Box b; { std::lock_guard<std::mutex> l2(s_m); memmove(s_b.m + 1, s_b.m, sizeof s_b.m - sizeof(Msg)); s_b.m[0] = m; if (s_b.n < 10) s_b.n++; b = s_b; s_rev++; } save("buscamsg", &b, sizeof b);
	}
	return put(s, r);
}
// Devuelve false para colgar. in: ya esta dentro; no: DAPNET no nos quiere
static bool line(int s, const Cfg& c, uint32_t g, char* l, bool& in, bool& no) {
	switch (l[0]) {
	case '+': case '-': case 0: return true;
	case '#': return page(s, c, l);
	case '2': { char t[8]; snprintf(t, sizeof t, ":%04X", unsigned(time(nullptr) * 10) & 0xFFFF); return put(s, std::string(l) + t + "\r\n+\r\n"); }      // reloj en decimas de segundo
	case '3': return put(s, "+\r\n");
	case '4': if (!in) { in = true; state(g, ON); } return put(s, "+\r\n");      // turnos de emision: es lo ultimo del saludo
	case '7': no = true; state(g, REFUSED, l[1] ? l + 2 : ""); return false;
	default: return put(s, "-\r\n");
	}
}
static void session(const Cfg& c, uint32_t g, bool& in, bool& no) {
	char p[8]; snprintf(p, sizeof p, "%u", c.host[0] ? c.port : PORT); addrinfo h = {}, *r = nullptr; h.ai_family = AF_INET; h.ai_socktype = SOCK_STREAM; netDns(); if (getaddrinfo(c.host[0] ? c.host : HOST, p, &h, &r) != 0 || !r) return;
	int s = socket(AF_INET, SOCK_STREAM, 0); if (s < 0) { freeaddrinfo(r); return; }
	timeval tv = {1, 0}, tw = {10, 0}; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tw, sizeof tw); int on = 1, idle = 60, every = 15, count = 4; setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on); setsockopt(s, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle); setsockopt(s, IPPROTO_TCP, TCP_KEEPINTVL, &every, sizeof every); setsockopt(s, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof count);
	bool up = connect(s, r->ai_addr, r->ai_addrlen) == 0; freeaddrinfo(r); std::string v = esp_app_get_description()->version; if (v.empty() || !isdigit((unsigned char)v[0])) v = "0.0";
	if (up && put(s, "[mmdvmhost-esp32 v" + v + " " + c.tx + " " + c.key + "]\r\n")) {
		char b[128], l[256]; size_t n = 0; bool big = false; int64_t t0 = esp_timer_get_time();
		while (g == s_gen && netUp() && (in || esp_timer_get_time() - t0 < 40000000)) {
			int k = recv(s, b, sizeof b, 0); if (k < 0) { if (errno == EAGAIN || errno == EWOULDBLOCK) continue; break; }
			if (k == 0) { if (n && !big) { l[n] = 0; line(s, c, g, l, in, no); } break; }      // el "7 ..." llega sin fin de linea
			bool ok = true; for (int i = 0; i < k && ok; i++) { if (b[i] == '\n') { while (n && l[n - 1] == '\r') n--; l[n] = 0; if (!big) ok = line(s, c, g, l, in, no); n = 0; big = false; } else if (n < sizeof l - 1) l[n++] = b[i]; else big = true; } if (!ok) break;
		}
	}
	close(s);
}
static void task(void*) {
	uint32_t was = 0; int wait = 0;
	for (;;) {
		Cfg c; uint32_t g; { std::lock_guard<std::mutex> l(s_m); c = s_c; g = s_gen; } if (g != was) { was = g; wait = 0; }
		if (!c.tx[0] || !netUp()) { state(g, c.tx[0] ? DOWN : OFF); vTaskDelay(pdMS_TO_TICKS(1000)); continue; }
		bool in = false, no = false; if (!wait) state(g, JOINING); session(c, g, in, no); if (!no) state(g, DOWN); if (in) wait = 0;
		wait = wait ? wait * 2 : no ? 60 : 10; if (wait > 600) wait = 600; for (int i = 0; i < wait && g == s_gen; i++) vTaskDelay(pdMS_TO_TICKS(1000));
	}
}
static void start() { if (!s_task) s_task = xTaskCreatePinnedToCore(task, "busca", 5120, nullptr, 2, nullptr, 0) == pdPASS; }

static esp_err_t get(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK; cJSON* j = cJSON_CreateObject(); { std::lock_guard<std::mutex> l(s_m); cJSON_AddStringToObject(j, "tx", s_c.tx); std::string q; for (uint32_t x : s_c.ric) if (x) q += (q.empty() ? "" : ", ") + std::to_string(x); cJSON_AddStringToObject(j, "ric", q.c_str()); cJSON_AddStringToObject(j, "host", s_c.host[0] ? (std::string(s_c.host) + ":" + std::to_string(s_c.port)).c_str() : ""); cJSON_AddNumberToObject(j, "st", s_st); cJSON_AddStringToObject(j, "why", s_why.c_str());
		cJSON* a = cJSON_AddArrayToObject(j, "msgs"); for (uint32_t i = 0; i < s_b.n; i++) { cJSON* m = cJSON_CreateObject(); cJSON_AddNumberToObject(m, "t", s_b.m[i].t); cJSON_AddNumberToObject(m, "ric", s_b.m[i].ric); cJSON_AddStringToObject(m, "x", s_b.m[i].x); cJSON_AddItemToArray(a, m); } }
	char* s = cJSON_PrintUnformatted(j); cJSON_Delete(j); if (!s) return httpd_resp_send_500(r); httpd_resp_set_type(r, "application/json"); httpd_resp_set_hdr(r, "Cache-Control", "no-store"); esp_err_t e = httpd_resp_sendstr(r, s); cJSON_free(s); return e;
}
// {"tx","key","ric":"130035, 8"} guarda (tx vacio lo quita; key vacia no la cambia; "host":"nombre:puerto" para otro servidor); {"clear":true} borra los mensajes
static esp_err_t set(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK; char b[512]; size_t n = 0; if (r->content_len >= sizeof b) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Datos no validos"); while (n < r->content_len) { int k = httpd_req_recv(r, b + n, r->content_len - n); if (k <= 0) return ESP_FAIL; n += k; } b[n] = 0; cJSON* j = cJSON_Parse(b); memset(b, 0, sizeof b);
	auto str = [&](const char* k) { const char* s = cJSON_GetStringValue(cJSON_GetObjectItem(j, k)); return std::string(s ? s : ""); }; bool clear = cJSON_IsTrue(cJSON_GetObjectItem(j, "clear")), has = cJSON_HasObjectItem(j, "tx"); std::string tx = str("tx"), key = str("key"), ric = str("ric"), host = str("host"); cJSON_Delete(j);
	auto bad = [&](const char* w) { return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, w); };
	if (clear) { static Box z; { std::lock_guard<std::mutex> l(s_m); s_b = {}; s_rev++; } save("buscamsg", &z, sizeof z); return httpd_resp_sendstr(r, "ok"); }
	if (!has) return bad("Datos no validos"); Cfg c = {}, old; { std::lock_guard<std::mutex> l(s_m); old = s_c; }
	if (!tx.empty()) {
		for (char& x : tx) { x = tolower((unsigned char)x); if (!isalnum((unsigned char)x) && x != '_') return bad("Nombre de transmisor no valido"); } for (char x : key) if (!isalnum((unsigned char)x)) return bad("La clave del transmisor solo tiene letras y numeros");
		if (tx.size() >= sizeof c.tx || key.size() >= sizeof c.key || host.size() >= sizeof c.host) return bad("Datos no validos"); strlcpy(c.tx, tx.c_str(), sizeof c.tx); if (key.empty() && tx == old.tx) key = old.key; if (key.empty()) return bad("Falta la clave del transmisor"); strlcpy(c.key, key.c_str(), sizeof c.key);
		size_t q = 0; for (const char* p = ric.c_str(); *p;) { if (*p == ',' || *p == ' ') { p++; continue; } char* e; unsigned long v = strtoul(p, &e, 10); if (e == p || (*e && *e != ',' && *e != ' ') || !v || v > 2097151 || q >= 4) return bad("El numero de busca va del 1 al 2097151, y caben cuatro"); c.ric[q++] = v; p = e; } if (!q) return bad("Falta el numero de tu busca");
		if (!host.empty()) { size_t k = host.find(':'); int p = k == std::string::npos ? PORT : atoi(host.c_str() + k + 1); if (p < 1 || p > 65535) return bad("Datos no validos"); strlcpy(c.host, host.substr(0, k).c_str(), sizeof c.host); c.port = p; }
	}
	save("busca", &c, sizeof c); { std::lock_guard<std::mutex> l(s_m); s_c = c; s_st = c.tx[0] ? JOINING : OFF; s_why.clear(); s_gen++; s_rev++; } if (c.tx[0]) start(); return httpd_resp_sendstr(r, "ok");
}
int32_t buscaRev() { std::lock_guard<std::mutex> l(s_m); return s_c.tx[0] ? int32_t(s_rev & 0x7FFFFFFF) : -1; }
void buscaInit() {
	s_rev = esp_random() >> 2; nvs_handle_t h; if (nvs_open(netNs(), NVS_READONLY, &h) != ESP_OK) return; size_t l = sizeof s_c; if (nvs_get_blob(h, "busca", &s_c, &l) != ESP_OK || l != sizeof s_c) s_c = {}; l = sizeof s_b; if (nvs_get_blob(h, "buscamsg", &s_b, &l) != ESP_OK || l != sizeof s_b || s_b.n > 10) s_b = {}; nvs_close(h); if (s_c.tx[0]) start();
}
void buscaRegister(httpd_handle_t h) { const httpd_uri_t u[] = {{"/api/busca", HTTP_GET, get, nullptr}, {"/api/busca", HTTP_POST, set, nullptr}}; for (auto& x : u) httpd_register_uri_handler(h, &x); }
