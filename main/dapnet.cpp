// SPDX-License-Identifier: GPL-2.0-or-later
#include "dapnet.h"
#include "listen.h"
#include "net.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include "nvs.h"
#include <cctype>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#ifndef DAPNET_API
#define DAPNET_API "https://hampager.de/api"
#endif
struct Acc { char user[24], pass[64]; };
enum { NONE, GROUPS, SEND };
// s_res: respuesta HTTP; -1 no se pudo conectar; -2 se corto despues de mandarlo, y no se sabe si llego
static std::mutex s_m; static Acc s_a; static int s_op, s_res; static bool s_run; static std::string s_body, s_groups;
static bool clean(const std::string& s, const char* also) { for (char c : s) if (!isalnum((unsigned char)c) && !strchr(also, c)) return false; return !s.empty(); }
// Los nombres de los grupos, segun llega la respuesta: entera puede pasar de 100 KB.
struct Names {
	std::string out, w; int st = 0; bool key = false, esc = false;      // st: 0 fuera de comillas, 1 dentro
	void put(char c) {
		if (st) { if (esc) { esc = false; w += '?'; } else if (c == '\\') esc = true; else if (c == '"') { st = 0; if (key) { key = false; if (w.size() < 40 && clean(w, "-_") && out.size() < 16000) out += (out.empty() ? "\"" : ",\"") + w + "\""; w.clear(); } } else if (w.size() < 64) w += c; return; }
		if (c == '"') { st = 1; w.clear(); } else if (c == ':') key = w == "name"; else if (!isspace((unsigned char)c)) { key = false; if (c != ':') w.clear(); }
	}
};
static int call(const Acc& a, const std::string& body, Names* n) {
	std::string u = a.user, ua = std::string("mmdvmhost-esp32/") + esp_app_get_description()->version, url = std::string(DAPNET_API) + (n ? "/transmitterGroups" : "/calls"); u += ':'; u += a.pass; unsigned char e[136]; size_t l = 0; if (mbedtls_base64_encode(e, sizeof e, &l, (const unsigned char*)u.data(), u.size()) != 0) return -1; std::string au = "Basic " + std::string((char*)e, l);
	esp_http_client_config_t c = {}; c.url = url.c_str(); c.user_agent = ua.c_str(); c.crt_bundle_attach = esp_crt_bundle_attach; c.timeout_ms = 10000; c.method = n ? HTTP_METHOD_GET : HTTP_METHOD_POST; c.buffer_size_tx = 1024; netDns();
	esp_http_client_handle_t h = esp_http_client_init(&c); if (!h) return -1; esp_http_client_set_header(h, "Authorization", au.c_str()); if (!n) esp_http_client_set_header(h, "Content-Type", "application/json"); int r = -1;
	if (esp_http_client_open(h, body.size()) == ESP_OK) {
		if (!n) r = -2;
		if ((body.empty() || esp_http_client_write(h, body.data(), body.size()) == int(body.size())) && esp_http_client_fetch_headers(h) >= 0) {
			int st = esp_http_client_get_status_code(h); if (st > 0) r = st;
			if (n && st == 200) { char b[512]; int k; while ((k = esp_http_client_read(h, b, sizeof b)) > 0) for (int i = 0; i < k; i++) n->put(b[i]); if (k < 0 || !esp_http_client_is_complete_data_received(h)) r = -1; }
		}
	}
	esp_http_client_cleanup(h); return r;
}
static void task(void*) {
	Acc a; std::string b; int op; { std::lock_guard<std::mutex> l(s_m); a = s_a; b = s_body; op = s_op; }
	{ Names n; int r = call(a, op == SEND ? b : "", op == GROUPS ? &n : nullptr); std::lock_guard<std::mutex> l(s_m); if (!strcmp(a.user, s_a.user) && !strcmp(a.pass, s_a.pass)) { s_res = r; if (op == GROUPS && r == 200) s_groups = n.out; } else s_res = 0; s_body.clear(); s_run = false; }
	b = std::string(); vTaskDelete(nullptr);
}
static bool go(int op) {      // con s_m cogido
	if (s_run || !netUp()) return false; s_op = op; s_res = 0; s_run = true;
	if (xTaskCreatePinnedToCore(task, "dapnet", 8192, nullptr, 2, nullptr, 0) != pdPASS) s_run = false; return s_run;
}
// ?g pide a DAPNET la lista de zonas, que de paso comprueba la cuenta
static esp_err_t get(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK; std::string c, o; uint32_t id; listenOwner(c, id); char b[96];
	{ std::lock_guard<std::mutex> l(s_m); if (strstr(r->uri, "?g") && s_a.user[0] && s_groups.empty()) go(GROUPS);
		o = "{\"user\":\"" + std::string(s_a.user) + "\",\"call\":\"" + c + "\""; snprintf(b, sizeof b, ",\"busy\":%s,\"op\":%d,\"res\":%d,\"groups\":[", s_run ? "true" : "false", s_op, s_res); o += b; o += s_groups; o += "]}"; }
	httpd_resp_set_type(r, "application/json"); httpd_resp_set_hdr(r, "Cache-Control", "no-store"); return httpd_resp_send(r, o.data(), o.size());
}
static cJSON* body(httpd_req_t* r) {
	char b[512]; size_t n = 0; if (r->content_len >= sizeof b) return nullptr; while (n < r->content_len) { int k = httpd_req_recv(r, b + n, r->content_len - n); if (k <= 0) return nullptr; n += k; } b[n] = 0; cJSON* j = cJSON_Parse(b); memset(b, 0, sizeof b); return j;
}
static std::string str(const cJSON* j, const char* k) { const char* s = cJSON_GetStringValue(cJSON_GetObjectItem(j, k)); return s ? s : ""; }
static std::string low(std::string s) { for (char& c : s) c = tolower((unsigned char)c); return s; }
// {"user","pass"} guarda la cuenta (user vacio la borra); {"to","text","group"} envia
static esp_err_t set(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK; cJSON* j = body(r); if (!j) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Datos no validos");
	bool acc = cJSON_HasObjectItem(j, "user"); std::string user = low(str(j, "user")), pass = str(j, "pass"), to = low(str(j, "to")), text = str(j, "text"), group = low(str(j, "group")), c; cJSON_Delete(j); const char* no = nullptr; uint32_t id;
	if (acc) {
		Acc a = {}; if (!user.empty()) { if (!clean(user, "-_") || user.size() >= sizeof a.user || pass.empty() || pass.size() >= sizeof a.pass) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Datos no validos"); strlcpy(a.user, user.c_str(), sizeof a.user); strlcpy(a.pass, pass.c_str(), sizeof a.pass); }
		std::lock_guard<std::mutex> l(s_m); if (s_run) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Espera a que termine el anterior");
		nvs_handle_t h; esp_err_t e = nvs_open(netNs(), NVS_READWRITE, &h); if (e == ESP_OK) { e = nvs_set_blob(h, "dapnet", &a, sizeof a); if (e == ESP_OK) e = nvs_commit(h); nvs_close(h); } if (e != ESP_OK) return httpd_resp_send_err(r, HTTPD_500_INTERNAL_SERVER_ERROR, "Fallo interno de la placa; prueba otra vez");
		s_a = a; s_groups.clear(); s_res = 0; s_op = NONE; if (a.user[0]) go(GROUPS); return httpd_resp_sendstr(r, "ok");
	}
	listenOwner(c, id); for (char x : text) if (x < 32 || x > 126) no = "Datos no validos"; if (c.empty()) no = "Falta tu indicativo"; else text = c + ": " + text;      // siempre firmado: el busca no muestra quien envia
	if (!clean(to, "-") || !clean(group, "-_") || to.size() > 20 || group.size() > 40 || text.size() <= c.size() + 2 || text.size() > 80) no = "Datos no validos";
	std::lock_guard<std::mutex> l(s_m); if (!s_a.user[0]) no = "Falta tu cuenta de DAPNET"; else if (s_run) no = "Espera a que termine el anterior"; if (no) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, no);
	j = cJSON_CreateObject(); cJSON_AddStringToObject(j, "text", text.c_str()); cJSON_AddItemToArray(cJSON_AddArrayToObject(j, "callSignNames"), cJSON_CreateString(to.c_str())); cJSON_AddItemToArray(cJSON_AddArrayToObject(j, "transmitterGroupNames"), cJSON_CreateString(group.c_str())); cJSON_AddBoolToObject(j, "emergency", false);
	char* s = cJSON_PrintUnformatted(j); cJSON_Delete(j); if (s) { s_body = s; cJSON_free(s); } if (!s || !go(SEND)) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "La placa no tiene internet"); return httpd_resp_sendstr(r, "ok");
}
bool dapnetOn() { std::lock_guard<std::mutex> l(s_m); return s_a.user[0]; }
void dapnetInit() { nvs_handle_t h; size_t l = sizeof s_a; if (nvs_open(netNs(), NVS_READONLY, &h) != ESP_OK) return; if (nvs_get_blob(h, "dapnet", &s_a, &l) != ESP_OK || l != sizeof s_a) s_a = {}; nvs_close(h); s_a.user[sizeof s_a.user - 1] = s_a.pass[sizeof s_a.pass - 1] = 0; }
void dapnetRegister(httpd_handle_t h) { const httpd_uri_t u[] = {{"/api/dapnet", HTTP_GET, get, nullptr}, {"/api/dapnet", HTTP_POST, set, nullptr}}; for (auto& x : u) httpd_register_uri_handler(h, &x); }
