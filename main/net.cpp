// WiFi: se conecta a la red guardada y mantiene su propia WiFi mientras haga falta.
#include "net.h"
#include "listen.h"
#include "esp_app_desc.h"
#include "hal/usb_serial_jtag_ll.h"
#include "cJSON.h"
#include "esp_event.h"
#include "esp_attr.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "lwip/sockets.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include "mdns.h"
#include "nvs.h"
#include <atomic>
#include <cstring>
extern const char i18_a[] asm("_binary_i18n_js_gz_start"), i18_b[] asm("_binary_i18n_js_gz_end");
extern const char wiz_a[] asm("_binary_asistente_html_gz_start"), wiz_b[] asm("_binary_asistente_html_gz_end");
extern const char cfg_a[] asm("_binary_config_html_gz_start"), cfg_b[] asm("_binary_config_html_gz_end");
static char s_key[64], s_call[12], s_ssid[33], s_pass[65];
static SemaphoreHandle_t s_m;                         // protege s_ssid y s_pass
static std::atomic<bool> s_up{false}, s_scan{false}, s_ap{true};
static std::atomic<int> s_reason{0}, s_clients{0};
static std::atomic<uint32_t> s_ip{0}, s_since{0}, s_try{0};
static uint32_t secs() { return uint32_t(esp_timer_get_time() / 1000000); }
const char* netAdminKey() { return s_key; }
// Modo de prueba: un arranque como placa nueva, con ajustes aparte. El siguiente reinicio vuelve a lo normal.
static RTC_NOINIT_ATTR uint32_t s_magic; static bool s_test = false; static std::atomic<bool> s_own{false};
const char* netNs() { return s_test ? "hstest" : "hs"; }
bool netOwned() { return s_own; }
std::string netCall() { return s_call; }
static uint8_t s_chan = 6; static char s_seen[33]; static uint8_t s_seenCh = 0;      // red elegida y su canal, segun la ultima busqueda
static wifi_config_t apConfig() {
	uint8_t m[6]; esp_read_mac(m, ESP_MAC_WIFI_SOFTAP); wifi_config_t w = {}; w.ap.ssid_len = snprintf((char*)w.ap.ssid, sizeof w.ap.ssid, "MMDVM-%02X%02X", m[4], m[5]); w.ap.max_connection = 3; w.ap.channel = s_chan;
	if (s_own) { strlcpy((char*)w.ap.password, s_key, sizeof w.ap.password); w.ap.authmode = WIFI_AUTH_WPA2_PSK; } else w.ap.authmode = WIFI_AUTH_OPEN; return w;
}
static void wipe() { nvs_handle_t n; if (nvs_open(netNs(), NVS_READWRITE, &n) == ESP_OK) { nvs_erase_all(n); nvs_commit(n); nvs_close(n); } if (!s_test) { remove("/data/tls.pem"); remove("/data/tls-propio.pem"); } }
// Placa nueva: cualquier nombre lleva a la placa, y asi el movil abre solo el asistente.
// DNS de reserva (idea de Esteban, HP3ICC). El del router va siempre primero; si no contesta o da error, lwIP prueba el siguiente.
// Se llama antes de cada consulta porque el DHCP borra estos huecos al renovar. No se deja ninguno vacio: tras un error, lwIP no lo salta.
void netDns() {
	esp_netif_t* w = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF"); if (!w) return;
	const char* ip[] = {"1.1.1.1", "1.0.0.1"}; int k = 0;
	for (auto t : {ESP_NETIF_DNS_BACKUP, ESP_NETIF_DNS_FALLBACK}) {
		esp_netif_dns_info_t d = {};
		if (esp_netif_get_dns_info(w, t, &d) == ESP_OK && d.ip.u_addr.ip4.addr != 0) continue;   // ya hay uno, del router o nuestro
		d = {}; d.ip.type = ESP_IPADDR_TYPE_V4; d.ip.u_addr.ip4.addr = esp_ip4addr_aton(ip[k++]);
		esp_netif_set_dns_info(w, t, &d);
	}
}
static void dnsTask(void*) {
	int s = socket(AF_INET, SOCK_DGRAM, 0); sockaddr_in a = {}; a.sin_family = AF_INET; a.sin_port = htons(53); a.sin_addr.s_addr = inet_addr("192.168.4.1"); timeval tv = {2, 0}; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	if (s >= 0 && bind(s, (sockaddr*)&a, sizeof a) == 0) while (!s_own) {
		uint8_t b[300]; sockaddr_in f; socklen_t fl = sizeof f; int l = recvfrom(s, b, 256, 0, (sockaddr*)&f, &fl); if (l < 17 || (b[2] & 0x80) || b[4] || b[5] != 1) continue;
		int p = 12; while (p < l && b[p]) p += b[p] + 1; p += 5; if (p > l) continue; bool v4 = b[p - 4] == 0 && b[p - 3] == 1;
		b[2] = 0x84; b[3] = 0; b[7] = v4; b[8] = b[9] = b[10] = b[11] = 0; if (v4) { const uint8_t r[16] = {0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 10, 0, 4, 192, 168, 4, 1}; memcpy(b + p, r, 16); p += 16; } sendto(s, b, p, 0, (sockaddr*)&f, fl);
	}
	if (s >= 0) close(s); vTaskDelete(nullptr);
}

bool netUp() { return s_up; }
bool netConfigured();
static bool haveNet() { xSemaphoreTake(s_m, portMAX_DELAY); bool b = s_ssid[0]; xSemaphoreGive(s_m); return b; }
bool netConfigured() { return haveNet(); }
static void connectSta() {
	wifi_config_t w = {}; xSemaphoreTake(s_m, portMAX_DELAY);
	memcpy(w.sta.ssid, s_ssid, strlen(s_ssid)); memcpy(w.sta.password, s_pass, strlen(s_pass)); bool ok = s_ssid[0]; xSemaphoreGive(s_m);
	if (!ok) return;
	w.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
	if (s_clients > 0 && s_seenCh && !strcmp(s_seen, (char*)w.sta.ssid)) { w.sta.channel = s_seenCh; w.sta.scan_method = WIFI_FAST_SCAN; }      // sin barrer canales: el movil sigue atendido
 w.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL; w.sta.threshold.authmode = w.sta.password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN; w.sta.pmf_cfg.capable = true;
	s_try = secs(); if (esp_wifi_set_config(WIFI_IF_STA, &w) == ESP_OK) esp_wifi_connect();
}
static void onEvent(void*, esp_event_base_t b, int32_t id, void* d) {
	if (b == IP_EVENT && id == IP_EVENT_STA_GOT_IP) { s_ip = ((ip_event_got_ip_t*)d)->ip_info.ip.addr; s_reason = 0; s_since = secs(); s_up = true; printf("### conectado, IP " IPSTR "\n", IP2STR(&((ip_event_got_ip_t*)d)->ip_info.ip)); }
	else if (b == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) { int r = ((wifi_event_sta_disconnected_t*)d)->reason; printf("### WiFi de casa: motivo %d\n", r); if (r != WIFI_REASON_ASSOC_LEAVE) s_reason = r; if (s_up) s_since = secs(); s_up = false; s_ip = 0; s_try = secs(); }
	else if (b == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) s_clients++;
	else if (b == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED) { printf("### movil fuera de la WiFi propia, motivo %d\n", ((wifi_event_ap_stadisconnected_t*)d)->reason); if (s_clients > 0) s_clients--; }
	else if (b == WIFI_EVENT && id == WIFI_EVENT_AP_START) s_clients = 0;
}
static void setAp(bool on) { if (on == s_ap) return; s_ap = on; esp_wifi_set_mode(on ? WIFI_MODE_APSTA : WIFI_MODE_STA); if (on) { wifi_config_t w = apConfig(); esp_wifi_set_config(WIFI_IF_AP, &w); } printf("### WiFi propia %s\n", on ? "encendida" : "apagada"); }
static void cableTask(void*);
static void netTask(void*) {
	gpio_config_t g = {}; g.pin_bit_mask = 1; g.mode = GPIO_MODE_INPUT; g.pull_up_en = GPIO_PULLUP_ENABLE; gpio_config(&g); int held = 0;
	for (;;) {
		vTaskDelay(pdMS_TO_TICKS(1000)); uint32_t t = secs();
		held = gpio_get_level(GPIO_NUM_0) ? 0 : held + 1; if (held == 10) { printf("### BOOT 10 s: se borran los ajustes\n"); wipe(); esp_restart(); }
		// Con alguien en la WiFi propia se reintenta menos: cada busqueda le corta un momento.
		if (!s_up && !s_scan && haveNet() && t - s_try >= (s_clients > 0 ? 30u : 10u)) connectSta();
		if (s_up && s_clients == 0 && t - s_since > 120) setAp(false);
		if (!s_up && t - s_since > 60) setAp(true);
	}
}
void netStart() {
	s_test = s_magic == 0x7E57A515 && esp_reset_reason() == ESP_RST_SW; s_magic = 0; if (s_test) { wipe(); printf("### MODO DE PRUEBA: placa como nueva\n"); }
	s_m = xSemaphoreCreateMutex(); nvs_handle_t n; size_t l = sizeof s_key; ESP_ERROR_CHECK(nvs_open(netNs(), NVS_READWRITE, &n));
	esp_netif_create_default_wifi_ap(); esp_netif_create_default_wifi_sta();
	wifi_init_config_t c = WIFI_INIT_CONFIG_DEFAULT(); ESP_ERROR_CHECK(esp_wifi_init(&c)); esp_wifi_set_storage(WIFI_STORAGE_RAM);
	if (nvs_get_str(n, "appw", s_key, &l) != ESP_OK) { const char* k = "abcdefghjkmnpqrstuvwxyz23456789"; for (int i = 0; i < 10; i++) s_key[i] = k[esp_random() % 31]; s_key[10] = 0; nvs_set_str(n, "appw", s_key); nvs_commit(n); }
	l = sizeof s_ssid; if (nvs_get_str(n, "ssid", s_ssid, &l) != ESP_OK) s_ssid[0] = 0;
	l = sizeof s_pass; if (nvs_get_str(n, "pass", s_pass, &l) != ESP_OK) s_pass[0] = 0;
	l = sizeof s_call; if (nvs_get_str(n, "call", s_call, &l) != ESP_OK) s_call[0] = 0;
	uint8_t own = 0; nvs_get_u8(n, "own", &own); s_own = own || s_ssid[0];      // las placas de antes del asistente ya tienen WiFi
	nvs_close(n);
	esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, onEvent, nullptr); esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, onEvent, nullptr);
	wifi_config_t w = apConfig();
	ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA)); ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &w)); ESP_ERROR_CHECK(esp_wifi_start());
	// Placa nueva: su WiFi en el canal de la que mas fuerte llega, que suele ser la de casa. Si no, al conectarse cambiaria de canal y echaria al movil.
	if (!s_own) { wifi_scan_config_t sc = {}; uint16_t k = 1; wifi_ap_record_t a; if (esp_wifi_scan_start(&sc, true) == ESP_OK && esp_wifi_scan_get_ap_records(&k, &a) == ESP_OK && k && a.primary >= 1 && a.primary <= 13) { s_chan = a.primary; w = apConfig(); esp_wifi_set_config(WIFI_IF_AP, &w); } esp_wifi_clear_ap_list(); printf("### canal %u\n", s_chan); }
	if (s_own) printf("### WiFi %s clave %s http://192.168.4.1/config\n", w.ap.ssid, s_key); else { printf("### WiFi %s abierta: asistente en http://192.168.4.1/\n", w.ap.ssid); xTaskCreatePinnedToCore(dnsTask, "dns", 3072, nullptr, 3, nullptr, 0); }
	mdns_init(); mdns_hostname_set("mmdvm"); mdns_service_add(nullptr, "_http", "_tcp", 80, nullptr, 0);
	esp_sntp_config_t s = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org"); esp_netif_sntp_init(&s);
	xTaskCreatePinnedToCore(cableTask, "cable", 6144, nullptr, 2, nullptr, 0);
	connectSta(); xTaskCreatePinnedToCore(netTask, "net", 4096, nullptr, 4, nullptr, 0);
}
bool netAuth(httpd_req_t* r) {
	if (!s_own) { if (r->method != HTTP_POST || httpd_req_get_hdr_value_len(r, "X-MMDVM")) return true; httpd_resp_send_err(r, HTTPD_403_FORBIDDEN, "Falta la cabecera"); return false; }
	char h[128] = "", u[80]; unsigned char e[128]; size_t n = 0; int k = snprintf(u, sizeof u, "admin:%s", s_key);
	mbedtls_base64_encode(e, sizeof e, &n, (unsigned char*)u, k); e[n] = 0;
	bool ok = httpd_req_get_hdr_value_str(r, "Authorization", h, sizeof h) == ESP_OK && !strncmp(h, "Basic ", 6) && !strcmp(h + 6, (char*)e);
	if (!ok) { vTaskDelay(pdMS_TO_TICKS(300)); httpd_resp_set_status(r, "401 Unauthorized"); httpd_resp_set_hdr(r, "WWW-Authenticate", "Basic realm=\"MMDVM\""); httpd_resp_send(r, "Clave incorrecta", HTTPD_RESP_USE_STRLEN); return false; }
	// Otra pagina abierta en el navegador no puede mandar esta cabecera.
	if (r->method == HTTP_POST && httpd_req_get_hdr_value_len(r, "X-MMDVM") == 0) { httpd_resp_send_err(r, HTTPD_403_FORBIDDEN, "Falta la cabecera"); return false; }
	return true;
}
static esp_err_t sendJson(httpd_req_t* r, cJSON* j) { char* s = cJSON_PrintUnformatted(j); cJSON_Delete(j); httpd_resp_set_type(r, "application/json"); httpd_resp_set_hdr(r, "Cache-Control", "no-store"); esp_err_t e = httpd_resp_sendstr(r, s ? s : "{}"); cJSON_free(s); return e; }
static esp_err_t page(httpd_req_t* r) { if (!netAuth(r)) return ESP_OK; httpd_resp_set_type(r, "text/html; charset=utf-8"); httpd_resp_set_hdr(r, "Content-Encoding", "gzip"); return httpd_resp_send(r, cfg_a, cfg_b - cfg_a); }
static esp_err_t wifiGet(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK;
	cJSON* j = cJSON_CreateObject(); xSemaphoreTake(s_m, portMAX_DELAY); cJSON_AddStringToObject(j, "ssid", s_ssid); xSemaphoreGive(s_m);
	cJSON_AddBoolToObject(j, "up", s_up); cJSON_AddNumberToObject(j, "reason", s_reason); char ip[16] = ""; if (s_up) { esp_ip4_addr_t a = { s_ip }; snprintf(ip, sizeof ip, IPSTR, IP2STR(&a)); } cJSON_AddStringToObject(j, "ip", ip);
	wifi_ap_record_t a; if (s_up && esp_wifi_sta_get_ap_info(&a) == ESP_OK) cJSON_AddNumberToObject(j, "rssi", a.rssi);
	return sendJson(r, j);
}
static struct { char ssid[33]; uint8_t ch; } s_lst[20]; static int s_nl = 0;
static esp_err_t scan(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK;
	s_scan = true; if (!s_up) esp_wifi_disconnect(); wifi_scan_config_t c = {}; esp_err_t e = esp_wifi_scan_start(&c, true); cJSON* j = cJSON_CreateArray();
	if (e == ESP_OK) { uint16_t n = 20; s_nl = 0; wifi_ap_record_t* a = (wifi_ap_record_t*)calloc(n, sizeof *a); if (a && esp_wifi_scan_get_ap_records(&n, a) == ESP_OK) for (int i = 0; i < n; i++) { if (!a[i].ssid[0]) continue; bool dup = false; for (int k = 0; k < i; k++) dup |= !strcmp((char*)a[k].ssid, (char*)a[i].ssid); if (dup) continue; strlcpy(s_lst[s_nl].ssid, (char*)a[i].ssid, 33); s_lst[s_nl++].ch = a[i].primary; cJSON* o = cJSON_CreateObject(); cJSON_AddStringToObject(o, "ssid", (char*)a[i].ssid); cJSON_AddNumberToObject(o, "rssi", a[i].rssi); cJSON_AddBoolToObject(o, "open", a[i].authmode == WIFI_AUTH_OPEN); cJSON_AddItemToArray(j, o); } free(a); esp_wifi_clear_ap_list(); }
	s_scan = false; s_try = secs(); return sendJson(r, j);
}
// Devuelven nullptr si va bien, o el motivo.
static const char* wifiSave(const char* s, const char* p) {
	char own[2][65] = {}; if (s_test && s && (!p || !*p)) {      // en el modo de prueba, sin clave = la WiFi que ya tenia la placa
		nvs_handle_t h; size_t a = 33, c = 65; if (nvs_open("hs", NVS_READONLY, &h) == ESP_OK) { if (nvs_get_str(h, "ssid", own[0], &a) == ESP_OK && !strcmp(own[0], s) && nvs_get_str(h, "pass", own[1], &c) == ESP_OK) p = own[1]; nvs_close(h); } }
	size_t ls = s ? strlen(s) : 0, lp = p ? strlen(p) : 0; if (ls < 1 || ls > 32) return "Falta el nombre de la WiFi"; if (lp && (lp < 8 || lp > 63)) return "La clave de la WiFi debe tener entre 8 y 63 caracteres";
	xSemaphoreTake(s_m, portMAX_DELAY); strcpy(s_ssid, s); strcpy(s_pass, p ? p : ""); xSemaphoreGive(s_m);
	nvs_handle_t h; esp_err_t e = nvs_open(netNs(), NVS_READWRITE, &h); if (e == ESP_OK) { e = nvs_set_str(h, "ssid", s); if (e == ESP_OK) e = nvs_set_str(h, "pass", p ? p : ""); if (e == ESP_OK) e = nvs_commit(h); nvs_close(h); }
	strlcpy(s_seen, s, sizeof s_seen); s_seenCh = 0; for (int i = 0; i < s_nl; i++) if (!strcmp(s_lst[i].ssid, s)) { s_seenCh = s_lst[i].ch; break; }
	return e == ESP_OK ? nullptr : "No se pudo guardar; prueba otra vez";
}
static void wifiGo() { s_reason = 0; esp_wifi_disconnect(); vTaskDelay(pdMS_TO_TICKS(200)); connectSta(); }
static char s_lang[3];      // idioma de las paginas: es, en o vacio (el del navegador)
static bool langSave(const char* l) { if (!l || (strcmp(l, "es") && strcmp(l, "en"))) return false; nvs_handle_t h; esp_err_t e = nvs_open(netNs(), NVS_READWRITE, &h); if (e == ESP_OK) { e = nvs_set_str(h, "lang", l); if (e == ESP_OK) e = nvs_commit(h); nvs_close(h); } if (e == ESP_OK) strlcpy(s_lang, l, sizeof s_lang); return e == ESP_OK; }
static void langLoad() { nvs_handle_t h; size_t l = sizeof s_lang; if (nvs_open(netNs(), NVS_READONLY, &h) == ESP_OK) { if (nvs_get_str(h, "lang", s_lang, &l) != ESP_OK) s_lang[0] = 0; nvs_close(h); } }
static esp_err_t langGet(httpd_req_t* r) { char b[40]; int n = snprintf(b, sizeof b, "globalThis.LANG0=\"%s\";", s_lang); httpd_resp_set_type(r, "text/javascript"); httpd_resp_set_hdr(r, "Cache-Control", "no-store"); return httpd_resp_send(r, b, n); }
static esp_err_t langSet(httpd_req_t* r) { if (!netAuth(r)) return ESP_OK; char b[4] = {}; if (r->content_len != 2 || httpd_req_recv(r, b, 2) != 2 || !langSave(b)) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Datos no validos"); return httpd_resp_sendstr(r, "ok"); }
static esp_err_t i18n(httpd_req_t* r) { httpd_resp_set_type(r, "text/javascript; charset=utf-8"); httpd_resp_set_hdr(r, "Content-Encoding", "gzip"); httpd_resp_set_hdr(r, "Cache-Control", "no-cache"); return httpd_resp_send(r, i18_a, i18_b - i18_a); }
static const char* ownSave(const char* k, const char* c) {
	bool ok = k && c && strlen(k) >= 8 && strlen(k) <= 63 && strlen(c) >= 3 && strlen(c) <= 8;
	if (ok) { for (const char* p = k; *p; p++) ok = ok && *p > 32 && *p < 127; for (const char* p = c; *p; p++) ok = ok && ((*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9')); } if (!ok) return "Clave o indicativo no validos";
	nvs_handle_t h; esp_err_t e = nvs_open(netNs(), NVS_READWRITE, &h); if (e == ESP_OK) { e = nvs_set_str(h, "appw", k); if (e == ESP_OK) e = nvs_set_str(h, "call", c); if (e == ESP_OK) e = nvs_set_u8(h, "own", 1); if (e == ESP_OK) e = nvs_commit(h); nvs_close(h); }
	if (e != ESP_OK) return "No se pudo guardar; prueba otra vez"; strlcpy(s_key, k, sizeof s_key); strlcpy(s_call, c, sizeof s_call); s_own = true; return nullptr;
}
// Alta por el cable USB, desde el instalador web. "MMDVM?" pregunta como esta; "MMDVM!{json}" la configura, solo si es nueva o se sabe su clave.
static void cableSay(cJSON* j) { char* t = cJSON_PrintUnformatted(j); cJSON_Delete(j); if (t) printf("\n@@%s\n", t); cJSON_free(t); fflush(stdout); }
static void cableLine(char* b) {
	cJSON* o = cJSON_CreateObject();
	if (!strcmp(b, "MMDVM?")) {
		char ip[16] = ""; if (s_up) { esp_ip4_addr_t a = { s_ip }; snprintf(ip, sizeof ip, IPSTR, IP2STR(&a)); }
		cJSON_AddStringToObject(o, "mmdvm", esp_app_get_description()->version); cJSON_AddBoolToObject(o, "own", s_own); cJSON_AddBoolToObject(o, "up", s_up); cJSON_AddStringToObject(o, "ip", ip); cJSON_AddNumberToObject(o, "reason", s_reason); return cableSay(o);
	}
	if (strncmp(b, "MMDVM!", 6)) return cJSON_Delete(o);
	cJSON* j = cJSON_Parse(b + 6); auto str = [&](const char* k) { return cJSON_GetStringValue(cJSON_GetObjectItem(j, k)); }; const char* k = str("key"); const char* no = !j ? "Datos no validos" : s_own && (!k || strcmp(k, s_key)) ? "Esta placa ya tiene clave: pon la suya o borrala entera" : ownSave(k, str("call"));
	const cJSON* a = cJSON_GetObjectItem(j, "nets"); for (int i = 0; !no && i < cJSON_GetArraySize(a); i++) if (!listenSet(cJSON_GetArrayItem(a, i), i)) no = "Una de las redes no es valida";
	if (!no) langSave(str("lang"));
	if (!no) no = wifiSave(str("ssid"), str("pass")); cJSON_Delete(j); if (no) cJSON_AddStringToObject(o, "error", no); else cJSON_AddTrueToObject(o, "ok"); cableSay(o); if (!no) wifiGo();
}
// Por el USB de la placa y, en las que tienen dos, por el del conversor serie (UART0): este sigue cuando el otro lleva el modem.
struct Cable { char* b; size_t n; bool skip; };
static const size_t CABLE_N = 2048;
static void cableFeed(Cable& c, const uint8_t* t, int k) {
	for (int i = 0; c.b && i < k; i++) { if (t[i] == '\n' || t[i] == '\r') { c.b[c.n] = 0; if (c.n && !c.skip) cableLine(c.b); memset(c.b, 0, c.n); c.n = 0; c.skip = false; } else if (c.n < CABLE_N - 1) c.b[c.n++] = t[i]; else c.skip = true; }
}
static void cableTask(void*) {
	langLoad(); vTaskDelay(pdMS_TO_TICKS(3000));      // que haya arrancado todo lo demas
	Cable usb = { (char*)heap_caps_malloc(CABLE_N, MALLOC_CAP_SPIRAM), 0, false }, ser = { (char*)heap_caps_malloc(CABLE_N, MALLOC_CAP_SPIRAM), 0, false };
	const bool uart = uart_driver_install(UART_NUM_0, 2048, 0, 0, nullptr, 0) == ESP_OK;
	for (;;) { uint8_t t[64];
		int k = usb_serial_jtag_ll_read_rxfifo(t, sizeof t); if (k > 0) cableFeed(usb, t, k);
		int u = uart ? uart_read_bytes(UART_NUM_0, t, sizeof t, 0) : 0; if (u > 0) cableFeed(ser, t, u);
		if (k <= 0 && u <= 0) vTaskDelay(pdMS_TO_TICKS(20)); }
}
static esp_err_t wifiSet(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK;
	char b[384]; int n = 0; if (r->content_len >= sizeof b) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Demasiado largo");
	while (n < (int)r->content_len) { int k = httpd_req_recv(r, b + n, r->content_len - n); if (k <= 0) return ESP_FAIL; n += k; } b[n] = 0;
	cJSON* j = cJSON_Parse(b); const char* s = cJSON_GetStringValue(cJSON_GetObjectItem(j, "ssid")); const char* p = cJSON_GetStringValue(cJSON_GetObjectItem(j, "pass"));
	const char* no = wifiSave(s, p); cJSON_Delete(j); memset(b, 0, sizeof b); if (no) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, no);
	httpd_resp_sendstr(r, "ok"); vTaskDelay(pdMS_TO_TICKS(300)); wifiGo(); return ESP_OK;
}
static esp_err_t wizard(httpd_req_t* r) { if (s_own) { httpd_resp_set_status(r, "302 Found"); httpd_resp_set_hdr(r, "Location", "/config"); return httpd_resp_send(r, nullptr, 0); } httpd_resp_set_type(r, "text/html; charset=utf-8"); httpd_resp_set_hdr(r, "Cache-Control", "no-store"); httpd_resp_set_hdr(r, "Content-Encoding", "gzip"); return httpd_resp_send(r, wiz_a, wiz_b - wiz_a); }
static esp_err_t lost(httpd_req_t* r, httpd_err_code_t) { if (s_own) return httpd_resp_send_404(r), ESP_FAIL; httpd_resp_set_status(r, "302 Found"); httpd_resp_set_hdr(r, "Location", "http://192.168.4.1/asistente"); return httpd_resp_send(r, "Asistente", HTTPD_RESP_USE_STRLEN); }
// Pone dueno a la placa: a partir de aqui todo pide la clave.
static esp_err_t setup(httpd_req_t* r) {
	if (s_own) return httpd_resp_send_err(r, HTTPD_403_FORBIDDEN, "La placa ya esta configurada"); if (!netAuth(r)) return ESP_OK; char b[256]; int n = 0; if (r->content_len >= sizeof b) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Demasiado largo");
	while (n < (int)r->content_len) { int k = httpd_req_recv(r, b + n, r->content_len - n); if (k <= 0) return ESP_FAIL; n += k; } b[n] = 0; cJSON* j = cJSON_Parse(b); memset(b, 0, sizeof b);
	const char* no = ownSave(cJSON_GetStringValue(cJSON_GetObjectItem(j, "key")), cJSON_GetStringValue(cJSON_GetObjectItem(j, "call"))); if (!no) langSave(cJSON_GetStringValue(cJSON_GetObjectItem(j, "lang"))); cJSON_Delete(j); return no ? httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, no) : httpd_resp_sendstr(r, "ok");
}
static esp_err_t keySet(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK; char b[70]; int n = 0; if (r->content_len < 8 || r->content_len > 63) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "La clave debe tener entre 8 y 63 caracteres"); while (n < (int)r->content_len) { int k = httpd_req_recv(r, b + n, r->content_len - n); if (k <= 0) return ESP_FAIL; n += k; } b[n] = 0;
	for (int i = 0; i < n; i++) if (b[i] <= 32 || b[i] > 126) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Sin espacios ni acentos"); nvs_handle_t h; esp_err_t e = nvs_open(netNs(), NVS_READWRITE, &h); if (e == ESP_OK) { e = nvs_set_str(h, "appw", b); if (e == ESP_OK) e = nvs_commit(h); nvs_close(h); }
	if (e != ESP_OK) return httpd_resp_send_err(r, HTTPD_500_INTERNAL_SERVER_ERROR, "No se pudo guardar; prueba otra vez"); strlcpy(s_key, b, sizeof s_key); if (s_ap) { wifi_config_t w = apConfig(); esp_wifi_set_config(WIFI_IF_AP, &w); } return httpd_resp_sendstr(r, "ok");
}
static esp_err_t testMode(httpd_req_t* r) { if (!netAuth(r)) return ESP_OK; httpd_resp_sendstr(r, "ok"); vTaskDelay(pdMS_TO_TICKS(500)); s_magic = 0x7E57A515; esp_restart(); return ESP_OK; }
void netRegister(httpd_handle_t h) {
	const httpd_uri_t u[] = { {"/config", HTTP_GET, page, nullptr}, {"/api/wifi", HTTP_GET, wifiGet, nullptr}, {"/api/wifi", HTTP_POST, wifiSet, nullptr}, {"/api/scan", HTTP_GET, scan, nullptr}, {"/asistente", HTTP_GET, wizard, nullptr}, {"/api/setup", HTTP_POST, setup, nullptr}, {"/api/prueba", HTTP_POST, testMode, nullptr}, {"/api/key", HTTP_POST, keySet, nullptr}, {"/lang.js", HTTP_GET, langGet, nullptr}, {"/i18n.js", HTTP_GET, i18n, nullptr}, {"/api/lang", HTTP_POST, langSet, nullptr} }; httpd_register_err_handler(h, HTTPD_404_NOT_FOUND, lost);
	for (auto& x : u) httpd_register_uri_handler(h, &x);
}
