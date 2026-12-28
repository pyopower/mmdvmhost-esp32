#include "web.h"
#include "port.h"
#include "net.h"
#include "modem.h"
#include "names.h"
#include "dapnet.h"
#include "busca.h"
#include "esp_app_desc.h"
#include "listen.h"
#include "tls.h"
#include "esp_http_server.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "driver/temperature_sensor.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <ctime>
#include <cstring>
#include <string>
extern const uint8_t html_a[] asm("_binary_index_html_gz_start"), html_b[] asm("_binary_index_html_gz_end");
static void js(std::string& o, const char* s) { o += '"'; for (; *s; s++) { unsigned char c = *s; if (c == '"' || c == '\\') { o += '\\'; o += c; } else if (c < 32) o += ' '; else o += c; } o += '"'; }
static temperature_sensor_handle_t s_ts;
// El mismo JSON que daba el colector del panel.
static std::string state() {
	Station s = stationGet(); { std::string oc; uint32_t oi; listenOwner(oc, oi); if (!oc.empty()) { strlcpy(s.call, oc.c_str(), sizeof s.call);  s.id = oi; } }  auto b = [](bool x) { return x ? "true" : "false"; }; float t = 0; char n[64]; time_t now = time(nullptr); unsigned up = esp_timer_get_time() / 1000000;
	std::string o = "{\"firmware\":"; js(o, s.fw); o += ",\"station\":{\"call\":"; js(o, s.call); o += ",\"id\":\"" + std::to_string(s.id) + "\",\"location\":"; js(o, s.loc);
	o += ",\"rx\":" + std::to_string(s.rx) + ",\"tx\":" + std::to_string(s.tx) + ",\"modes\":{\"D-Star\":" + b(s.dstar) + ",\"DMR\":" + b(s.dmr) + ",\"YSF\":" + b(s.ysf) + ",\"P25\":" + b(s.p25) + ",\"NXDN\":" + b(s.nxdn) + ",\"M17\":" + b(s.m17) + ",\"POCSAG\":" + b(dapnetOn() || buscaRev() >= 0) + "},\"duplex\":" + b(s.duplex) + ",\"sfr\":" + b(s.sfr) + ",\"control\":false,\"temp\":";
	if (s_ts && temperature_sensor_get_celsius(s_ts, &t) == ESP_OK) { snprintf(n, sizeof n, "%.0f", t); o += n; } else o += "null";
	{ std::string c; unsigned k = listenLink(c); o += "},\"link\":{\"state\":" + std::to_string(k) + ",\"name\":"; js(o, c.c_str()); }
	o += "},\"links\":"; js(o, listenLinks().c_str()); o += ",\"mode\":\"Idle\",\"source\":\"esp32\",\"names\":{\"dmr\":1,\"nxdn\":1},\"heard\":["; bool f = true;
	activitySnapshot([&](const Activity& a) {
		if (!f) o += ','; f = false; o += "{\"time\":" + std::to_string((long long)now - up + a.startS) + ",\"mode\":"; js(o, a.mode); if (a.slot) o += ",\"slot\":\"" + std::to_string(a.slot) + "\"";
		o += a.origin[0] == 'R' ? ",\"src\":\"RF\"" : ",\"src\":\"RED\""; std::string call, name; bool known = !a.ta[0] && nameGet(a.src, !strcmp(a.mode, "NXDN"), call, name);      // con Talker Alias no se pregunta
		o += ",\"from\":"; js(o, known ? call.c_str() : a.src); if (known) { o += ",\"id\":"; js(o, a.src); } o += ",\"to\":"; js(o, a.dst); if (known || a.ta[0]) { o += ",\"name\":"; js(o, known ? name.c_str() : a.ta); }
		if (a.active) o += ",\"active\":true"; else { snprintf(n, sizeof n, ",\"active\":false,\"secs\":%u,\"ber\":%.1f", a.durS, a.ber); o += n; } if (a.rssi) o += ",\"rssi\":" + std::to_string(a.rssi); o += '}'; });
	return o + "]}";
}
// Panel en directo: un solo hilo reparte los cambios entre los navegadores abiertos.
static const int VIEWERS = 3;
static httpd_req_t* s_view[VIEWERS]; static bool s_new[VIEWERS]; static SemaphoreHandle_t s_vm;
static void liveTask(void*) {
	unsigned ver = 0; int64_t ka = 0;
	for (;;) {
		vTaskDelay(pdMS_TO_TICKS(100)); unsigned v = activityVersion() + namesVersion() + listenLinkVer() * 1000003u; int64_t t = esp_timer_get_time(); bool beat = t - ka > 15000000, any = false;
		xSemaphoreTake(s_vm, portMAX_DELAY); for (int i = 0; i < VIEWERS; i++) any |= s_view[i] && (s_new[i] || v != ver || beat); std::string msg; if (any) msg = "event: state\ndata: " + state() + "\n\n";
		for (int i = 0; i < VIEWERS; i++) { if (!s_view[i] || !(s_new[i] || v != ver || beat)) continue; s_new[i] = false; if (httpd_resp_send_chunk(s_view[i], msg.data(), msg.size()) != ESP_OK) { httpd_sess_trigger_close(s_view[i]->handle, httpd_req_to_sockfd(s_view[i])); httpd_req_async_handler_complete(s_view[i]); s_view[i] = nullptr; } }
		xSemaphoreGive(s_vm); ver = v; if (beat) ka = t;
	}
}
static esp_err_t stream(httpd_req_t* r) {
	int k = -1; xSemaphoreTake(s_vm, portMAX_DELAY); for (int i = 0; i < VIEWERS; i++) if (!s_view[i]) k = i;
	if (k >= 0) { httpd_resp_set_type(r, "text/event-stream"); httpd_resp_set_hdr(r, "Cache-Control", "no-cache"); if (httpd_req_async_handler_begin(r, &s_view[k]) == ESP_OK) s_new[k] = true; else s_view[k] = nullptr; }
	xSemaphoreGive(s_vm); if (k < 0) { httpd_resp_set_status(r, "503 Service Unavailable"); return httpd_resp_sendstr(r, "Demasiados paneles abiertos"); } return ESP_OK;
}
static esp_err_t root(httpd_req_t* r) {
	
	if (!netConfigured()) { httpd_resp_set_status(r, "302 Found"); httpd_resp_set_hdr(r, "Location", "/config"); return httpd_resp_send(r, nullptr, 0); }
	httpd_resp_set_type(r, "text/html; charset=utf-8"); httpd_resp_set_hdr(r, "Content-Encoding", "gzip"); return httpd_resp_send(r, (const char*)html_a, html_b - html_a); }
static esp_err_t stat(httpd_req_t* r) { std::string s = state(); httpd_resp_set_type(r, "application/json"); httpd_resp_set_hdr(r, "Cache-Control", "no-store"); return httpd_resp_send(r, s.data(), s.size()); }
extern int g_cpu[2];
static esp_err_t sys(httpd_req_t* r) { char b[300];
#ifdef CONFIG_SPIRAM_MODE_OCT
	const char* hw = "-r8";
#else
	const char* hw = "";
#endif
	int n = snprintf(b, sizeof b, "{\"app\":\"%s\",\"hw\":\"%s\",\"up\":%u,\"reset\":%d,\"heap\":%u,\"min\":%u,\"psram\":%u,\"cpu\":[%d,%d],\"part\":\"%s\"}", esp_app_get_description()->version, hw, unsigned(esp_timer_get_time() / 1000000), esp_reset_reason(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), g_cpu[0], g_cpu[1], esp_ota_get_running_partition()->label); httpd_resp_set_type(r, "application/json"); return httpd_resp_send(r, b, n); }
static esp_err_t logs(httpd_req_t* r) { if (!netAuth(r)) return ESP_OK; std::string s; logSnapshot(s); httpd_resp_set_type(r, "text/plain; charset=utf-8"); return httpd_resp_send(r, s.data(), s.size()); }
static esp_err_t update(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK;
	const esp_partition_t* p = esp_ota_get_next_update_partition(nullptr); esp_ota_handle_t h; if (!p || r->content_len < 100000 || r->content_len > p->size) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Tamano no valido");
	char* b = (char*)malloc(4096); if (!b) return httpd_resp_send_500(r); esp_err_t e = esp_ota_begin(p, OTA_WITH_SEQUENTIAL_WRITES, &h); if (e != ESP_OK) { free(b); return httpd_resp_send_500(r); }
	int left = r->content_len, idle = 0; while (left > 0 && e == ESP_OK) { int n = httpd_req_recv(r, b, left < 4096 ? left : 4096); if (n == HTTPD_SOCK_ERR_TIMEOUT && ++idle < 6) continue; if (n <= 0) { e = ESP_FAIL; break; } idle = 0; e = esp_ota_write(h, b, n); left -= n; }
	free(b); if (e != ESP_OK) { esp_ota_abort(h); return ESP_FAIL; }
	if ((e = esp_ota_end(h)) != ESP_OK || (e = esp_ota_set_boot_partition(p)) != ESP_OK) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Firmware no valido");
	httpd_resp_sendstr(r, "Actualizado, reiniciando\n"); vTaskDelay(pdMS_TO_TICKS(800)); esp_restart(); return ESP_OK;
}
static void routes(httpd_handle_t h) {
	const httpd_uri_t u[] = { {"/panel", HTTP_GET, root, nullptr}, {"/api.php", HTTP_GET, stat, nullptr}, {"/live/stream", HTTP_GET, stream, nullptr}, {"/api/sys", HTTP_GET, sys, nullptr}, {"/api/log", HTTP_GET, logs, nullptr}, {"/api/update", HTTP_POST, update, nullptr} };
	for (auto& x : u) httpd_register_uri_handler(h, &x);
	listenStart(h); namesRegister(h); dapnetRegister(h); buscaRegister(h); tlsRegister(h); netRegister(h); modemRegister(h);
}
void webStart() {
	temperature_sensor_config_t tc = TEMPERATURE_SENSOR_CONFIG_DEFAULT(10, 80); if (temperature_sensor_install(&tc, &s_ts) == ESP_OK) temperature_sensor_enable(s_ts);
	httpd_handle_t h; httpd_config_t c = HTTPD_DEFAULT_CONFIG(); c.stack_size = 6144; c.lru_purge_enable = true; c.max_open_sockets = 7; c.max_uri_handlers = 48; c.core_id = 0; c.send_wait_timeout = 3;
	s_vm = xSemaphoreCreateMutex(); if (httpd_start(&h, &c) != ESP_OK) return;
	listenInit(); namesInit(); stationNames(nameGet); dapnetInit(); buscaInit(); routes(h);
	// Aparte: crear el certificado pide mucha mas pila que la del arranque.
	xTaskCreatePinnedToCore([](void*) { if (httpd_handle_t t = tlsStart()) routes(t); printf("### https: pila libre %u\n", (unsigned)uxTaskGetStackHighWaterMark(nullptr)); vTaskDelete(nullptr); }, "https", 12288, nullptr, 3, nullptr, 0); xTaskCreatePinnedToCore(liveTask, "panel", 6144, nullptr, 3, nullptr, 0);
}
