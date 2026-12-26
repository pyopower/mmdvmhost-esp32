// SPDX-License-Identifier: GPL-2.0-or-later
#include "listen.h"
#include "busca.h"
#include "net.h"
#include "modem.h"
#include "names.h"
#include "wiresx.h"
#include "port.h"
#include "M17.h"
#include "DMREmbeddedData.h"
#include "DMRTA.h"
#include "DMREMB.h"
#include "DMRFullLC.h"
#include "DMRSlotType.h"
#include "DMRDefines.h"
#include "Sync.h"
#include "NXDNDefines.h"
#include "NXDNFACCH1.h"
#include "NXDNLayer3.h"
#include "NXDNSACCH.h"
#include "P25Defines.h"
#include "CRC.h"
#include <cstdio>
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_app_desc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "mbedtls/sha256.h"
#include "esp_ota_ops.h"
#include "nvs.h"
#include <atomic>
#include <cstring>
#include <string>
extern const char page_a[] asm("_binary_escuchar_html_gz_start"), page_b[] asm("_binary_escuchar_html_gz_end");
extern const uint8_t js_a[] asm("_binary_voz_js_gz_start"), js_b[] asm("_binary_voz_js_gz_end"), wasm_a[] asm("_binary_voz_wasm_gz_start"), wasm_b[] asm("_binary_voz_wasm_gz_end");

enum Kind : uint8_t { M17K = 1, YSFK = 2, DMRK = 3, ODTPK = 4, P25K = 5, NXDNK = 6, DSTARK = 7 };      // ODTP: terminal suscrito a un TG, sin estaticos ni PTT
static bool isDmr(int k) { return k == DMRK || k == ODTPK; }
static bool isNum(int k) { return k == P25K || k == NXDNK; }      // los que van por numero: TG del reflector e ID propio
struct Net { char name[24], host[64], call[10], pass[64], opt[64]; uint8_t kind; uint16_t port; uint32_t id, tg; char module; };
static const int NETS = 16, TMP = 99;                  // TMP: lo marcado en /escuchar, sin guardar
struct Store { uint32_t magic; int32_t cur; Net n[NETS]; };
static const uint32_t MAGIC = 0x4D4C5331;
static Store* s_cfg; static Net s_tmp; static std::atomic<bool> s_kick{false}, s_keyed{true}; static std::atomic<int> s_via{0}; static uint32_t s_fall = 0, s_good = 0; static SemaphoreHandle_t s_m; static std::atomic<uint32_t> s_gen{1};
// Que red usa el walkie: 0 ninguna, 1 a 9 prefijo (7 = 7000214 es el TG 214 de esa red), DEFR sin prefijo.
static const uint8_t DEFR = 10; static const int AUX = 4; static const uint32_t PRE = 1000000;
static uint32_t s_nxid = 0;                             // NXDN ID del dueno, de 16 bits
static uint8_t s_pre[NETS], s_slot[NETS];               // s_slot: 1 o 2; en simplex todo va por el 2
static uint8_t s_auto[NETS];                             // conectar al arrancar: 0 sin elegir (solo las DMR), 1 si, 2 no
static int slotOf(int i) { return modemDuplex() && s_slot[i] == 1 ? 1 : 2; }
static std::atomic<int> s_rl[NETS];              // s_rl: estado de su conexion para el walkie
static std::atomic<int> s_link{0};                      // 0 parado, 1 conectando, 2 conectado, 3 rechazado
static char s_token[33]; struct Cli { int fd = -1; httpd_handle_t h = nullptr; bool operator==(const Cli& o) const { return fd == o.fd && h == o.h; } bool live() const { return fd >= 0 && httpd_ws_get_fd_info(h, fd) == HTTPD_WS_CLIENT_WEBSOCKET; } };
// Cada red va en su clave (n0..n15): NVS no reescribe lo que no cambia, y asi hay sitio y menos desgaste.
static void nvsStats(const char* t) { nvs_stats_t q; if (nvs_get_stats(nullptr, &q) == ESP_OK) printf("### ajustes: %s; usadas %u, libres %u, total %u\n", t, (unsigned)q.used_entries, (unsigned)q.available_entries, (unsigned)q.total_entries); }
// En que TG se habla: el elegido o, en una red con estaticos ("TS2=213;"), el primero de ellos.
static uint32_t sayTg(const Net& n) { if (n.tg || !isDmr(n.kind)) return n.tg; const char* p = strstr(n.opt, "TS2"); if (!p) return 0; while (*p && *p != '=') p++; uint32_t v = *p ? strtoul(p + 1, nullptr, 10) : 0; return v <= 16777215 ? v : 0; }
// Estado de la red elegida. Recien cambiada, hasta que arranca la sesion nueva, es "conectando": lo que haya es de la anterior.
static std::atomic<uint32_t> s_runGen{0};
static int linkNow() { return s_runGen == s_gen ? s_link.load() : s_cfg->cur < 0 ? 0 : 1; }
static bool savePre() { nvs_handle_t h; if (nvs_open(netNs(), NVS_READWRITE, &h) != ESP_OK) return false; bool ok = nvs_set_blob(h, "pre", s_pre, sizeof s_pre) == ESP_OK && nvs_set_blob(h, "slot", s_slot, sizeof s_slot) == ESP_OK && nvs_set_blob(h, "auto", s_auto, sizeof s_auto) == ESP_OK && nvs_commit(h) == ESP_OK; nvs_close(h); return ok; }
static bool save() {
	nvs_handle_t h; if (nvs_open(netNs(), NVS_READWRITE, &h) != ESP_OK) return false; bool ok = true; char k[8];
	for (int i = 0; i < NETS && ok; i++) { snprintf(k, sizeof k, "n%d", i); if (s_cfg->n[i].kind) ok = nvs_set_blob(h, k, &s_cfg->n[i], sizeof(Net)) == ESP_OK; else { esp_err_t e = nvs_erase_key(h, k); ok = e == ESP_OK || e == ESP_ERR_NVS_NOT_FOUND; } }
	ok = ok && nvs_set_blob(h, "tmp", &s_tmp, sizeof s_tmp) == ESP_OK && nvs_set_i32(h, "cur", s_cfg->cur) == ESP_OK && nvs_commit(h) == ESP_OK; nvs_close(h);
	if (!ok) nvsStats("no se pudo guardar"); return ok;
}
static bool load() {
	memset(s_cfg, 0, sizeof *s_cfg); nvs_handle_t h; if (nvs_open(netNs(), NVS_READWRITE, &h) != ESP_OK) return false; int32_t cur = -1; bool ok = nvs_get_i32(h, "cur", &cur) == ESP_OK, old = false; size_t l; char k[8];
	if (ok) {
		for (int i = 0; i < NETS; i++) { snprintf(k, sizeof k, "n%d", i); l = sizeof(Net); if (nvs_get_blob(h, k, &s_cfg->n[i], &l) != ESP_OK || l != sizeof(Net)) s_cfg->n[i] = Net(); } s_cfg->magic = MAGIC; s_cfg->cur = cur;
		// El formato viejo se quita cuando esta version ya es firme: si hubiera vuelta atras, la anterior lo necesita.
		esp_ota_img_states_t st; l = 0; if (nvs_get_blob(h, "nets", nullptr, &l) == ESP_OK && esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK && st == ESP_OTA_IMG_VALID) { nvs_erase_key(h, "nets"); nvs_commit(h); }
	} else { l = sizeof(Store); old = ok = nvs_get_blob(h, "nets", s_cfg, &l) == ESP_OK && l > 8 && (l - 8) % sizeof(Net) == 0 && s_cfg->magic == MAGIC; }
	if (nvs_get_u32(h, "nxid", &s_nxid) != ESP_OK) s_nxid = 0; l = sizeof s_pre; if (nvs_get_blob(h, "pre", s_pre, &l) != ESP_OK || l != sizeof s_pre) memset(s_pre, 0, sizeof s_pre); l = sizeof s_slot; if (nvs_get_blob(h, "slot", s_slot, &l) != ESP_OK || l != sizeof s_slot) memset(s_slot, 2, sizeof s_slot);
	l = sizeof s_auto; if (nvs_get_blob(h, "auto", s_auto, &l) != ESP_OK || l != sizeof s_auto) memset(s_auto, 0, sizeof s_auto);
	l = sizeof s_tmp; if (nvs_get_blob(h, "tmp", &s_tmp, &l) != ESP_OK || l != sizeof s_tmp) s_tmp = Net(); nvs_close(h); if (old) printf("### redes al formato nuevo: %s\n", save() ? "bien" : "sin sitio"); return ok;
}

// ---------------------------------------------------------------- reparto a los navegadores
struct Msg { uint16_t len; bool text; uint8_t d[200]; };
static QueueHandle_t s_q; static Cli s_fd[3]; static SemaphoreHandle_t s_fm;
static void push(bool text, const void* d, size_t n) { Msg m; if (n > sizeof m.d) return; m.len = n; m.text = text; memcpy(m.d, d, n); xQueueSend(s_q, &m, 0); }
static void sendTask(void*) {
	Msg m; for (;;) { if (xQueueReceive(s_q, &m, portMAX_DELAY) != pdTRUE) continue;
		Cli fd[3]; xSemaphoreTake(s_fm, portMAX_DELAY); for (int i = 0; i < 3; i++) fd[i] = s_fd[i]; xSemaphoreGive(s_fm);
		for (int i = 0; i < 3; i++) { if (fd[i].fd < 0) continue; httpd_ws_frame_t f = {}; f.final = true; f.type = m.text ? HTTPD_WS_TYPE_TEXT : HTTPD_WS_TYPE_BINARY; f.payload = m.d; f.len = m.len;
			if (fd[i].live() && httpd_ws_send_data(fd[i].h, fd[i].fd, &f) == ESP_OK) continue;      // lo envia la tarea del servidor: una sesion TLS no admite dos a la vez
			httpd_sess_trigger_close(fd[i].h, fd[i].fd); xSemaphoreTake(s_fm, portMAX_DELAY); if (s_fd[i] == fd[i]) s_fd[i] = Cli(); xSemaphoreGive(s_fm); } }
}
static std::string clean(const char* p, size_t n) { std::string s; for (size_t i = 0; i < n && p[i]; i++) if ((unsigned char)p[i] >= 32 && p[i] != '"' && p[i] != '\\') s += p[i]; while (!s.empty() && s.back() == ' ') s.pop_back(); return s; }

// ---------------------------------------------------------------- una red
// Ultima voz DMR enviada y recibida (hasta 15 s cada una), solo en RAM, para diagnosticar.
struct Rec { uint32_t n; uint8_t d[250][33]; }; static Rec* s_rec;
static void rec(int w, const uint8_t* v) { if (!s_rec) return; Rec& r = s_rec[w]; if (!v) r.n = 0; else if (r.n < 250) memcpy(r.d[r.n++], v, 33); }
struct TxMsg { uint8_t op, d[120]; };      // 1 empieza, 2 voz, 3 termina, 4 trama final de YSF para cuando termine
static QueueHandle_t s_txq; static std::atomic<bool> s_busy{false}, s_txOn{false}; static std::atomic<uint32_t> s_tg{0}; static std::atomic<unsigned> s_txLen{33}; static std::atomic<int> s_txFd{-1};
// Tramas DMR como las quieren las redes y MMDVMHost, por el slot 2; toRf() pone el que toque.
struct Hbp {
	uint8_t k = 0, q = 0; uint32_t id = 0, from = 0, to = 0; bool pv = false; CDMREmbeddedData e;
	void begin(uint32_t a, uint32_t d, bool p) { k = q = 0; id = esp_random() | 1; from = a; to = d; pv = p; e.setLC(CDMRLC(pv ? FLCO::USER_USER : FLCO::GROUP, from, to)); }
	void make(uint8_t* p, uint8_t ty, const uint8_t* ambe, uint32_t me) {      // ty: cabecera, final o 0 = voz
		memset(p, 0, 55); memcpy(p, "DMRD", 4); p[4] = q++; p[5] = from >> 16; p[6] = from >> 8; p[7] = from; p[8] = to >> 16; p[9] = to >> 8; p[10] = to; p[11] = me >> 24; p[12] = me >> 16; p[13] = me >> 8; p[14] = me; memcpy(p + 16, &id, 4); uint8_t* d = p + 20; p[15] = pv ? 0xC0 : 0x80;
		if (ty) { CDMRLC lc(pv ? FLCO::USER_USER : FLCO::GROUP, from, to); CDMRFullLC full; full.encode(lc, d, ty); CDMRSlotType st; st.setColorCode(1); st.setDataType(ty); st.getData(d); CSync::addDMRDataSync(d, false); p[15] |= 0x20 | ty; }
		else { memcpy(d, ambe, 33); if (k == 0) { CSync::addDMRAudioSync(d, false); p[15] |= 0x10; } else { CDMREMB m; m.setColorCode(1); m.setPI(false); m.setLCSS(e.getData(d, k)); m.getData(d); p[15] |= k; } k = (k + 1) % 6; }
	}
};
// ---- la radio DMR: MMDVMHost habla con un solo puerto y aqui se reparte entre las redes
static int s_hub = -1; static std::atomic<uint16_t> s_route[2][DEFR + 1], s_lastP[2];      // [0] slot 1, [1] slot 2
static std::atomic<const void*> s_airWho[3]; static std::atomic<int64_t> s_airT[3];      // [2] es el aire de P25
// Una red cada vez en cada slot hacia el walkie: la que habla se queda el aire 3 s mas, y 10 s la que acaba de usar el.
static bool air(int k, const void* me, int hold) { int64_t t = esp_timer_get_time() / 1000; if (!hold) hold = 3000; else { s_airWho[k] = me; s_airT[k] = t + hold; return true; } if (s_airWho[k] != me) { if (t < s_airT[k]) return false; s_airWho[k] = me; s_airT[k] = 0; } if (s_airT[k] < t + hold) s_airT[k] = t + hold; return true; }
static uint32_t dst3(const uint8_t* b) { return b[8] << 16 | b[9] << 8 | b[10]; }
static bool prefixed(const uint8_t* b) { uint32_t d = dst3(b); return !(b[15] & 0x40) && d >= PRE && d < 10 * PRE; }
static void hubTask(void*) {
	sockaddr_in a = {}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = htons(62031); int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0 || bind(fd, (sockaddr*)&a, sizeof a) != 0) { printf("### radio: no puedo abrir el puerto\n"); if (fd >= 0) ::close(fd); vTaskDeleteWithCaps(nullptr); return; } s_hub = fd; uint8_t b[200];
	for (;;) { int l = recv(fd, b, sizeof b, 0); if (l != 55 || memcmp(b, "DMRD", 4)) continue;
		int k = b[15] >> 7; uint16_t p = b[15] & 0x40 ? s_lastP[k].load() : 0; if (!p) p = s_route[k][prefixed(b) ? dst3(b) / PRE : DEFR]; if (!p) continue;      // las privadas, a la ultima red usada
		s_lastP[k] = p; a.sin_port = htons(p); sendto(fd, b, l, 0, (sockaddr*)&a, sizeof a); }
}
// ---- P25: MMDVMHost tambien habla con un solo puerto. Lo de la radio va a la sesion cuyo TG marque el walkie o, si no es de ninguna,
// a la de la web y si no a la primera fija. El TG llega en el registro 0x65: los tres anteriores de cada LDU1 esperan a saberlo.
static int s_p25 = -1; static std::atomic<uint32_t> s_p25Tg[AUX + 1];      // TG de cada sesion P25 ([0] la de la web); 0, libre
static const int P25_PORT = 42030;                                         // puerto interno de cada sesion, a partir de este
static int p25Pick(uint32_t tg) { for (int i = 0; i <= AUX; i++) if (tg && s_p25Tg[i] == tg) return i; for (int i = 0; i <= AUX; i++) if (s_p25Tg[i]) return i; return -1; }
static void p25Task(void*) {
	sockaddr_in a = {}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = htons(42020); int fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0 || bind(fd, (sockaddr*)&a, sizeof a) != 0) { printf("### radio: no puedo abrir el puerto de P25\n"); if (fd >= 0) ::close(fd); vTaskDeleteWithCaps(nullptr); return; } s_p25 = fd;
	uint8_t b[64], h[3][22]; int hl[3], n = 0, to = -1;
	auto out = [&](const uint8_t* d, int l) { if (to < 0) return; a.sin_port = htons(P25_PORT + to); sendto(fd, d, l, 0, (sockaddr*)&a, sizeof a); };
	for (;;) { int l = recv(fd, b, sizeof b, 0); if (l < 1 || b[0] < 0x62 || b[0] > 0x80) continue;
		if (b[0] <= 0x64) { if (b[0] == 0x62) n = 0; if (n < 3 && l <= 22) { memcpy(h[n], b, l); hl[n++] = l; } continue; }
		if (b[0] == 0x65 && l >= 4) { to = p25Pick(b[1] << 16 | b[2] << 8 | b[3]); for (int i = 0; i < n; i++) out(h[i], hl[i]); n = 0; }
		out(b, l); if (b[0] == 0x80) { to = -1; n = 0; }
	}
}
// Cambia el TG de una transmision ya hecha, por dentro y por fuera, y respeta el Talker Alias (sale una supertrama mas tarde).
static bool auxSame(int k, const Net& n);
struct Rew {
	CDMREmbeddedData e[2]; int o = 0; bool have = false; uint32_t id = 0;
	void go(uint8_t* b, uint32_t to) {
		uint32_t from = b[5] << 16 | b[6] << 8 | b[7], s; memcpy(&s, b + 16, 4); uint8_t f = b[15], *d = b + 20; b[8] = to >> 16; b[9] = to >> 8; b[10] = to; CDMRLC lc(FLCO::GROUP, from, to);
		if (s != id) { id = s; e[o].setLC(lc); e[1 - o].reset(); have = false; }
		if (f & 0x20) { uint8_t t = f & 15; if (t == DT_VOICE_LC_HEADER || t == DT_TERMINATOR_WITH_LC) { CDMRFullLC full; full.encode(lc, d, t); } return; }
		if (f & 0x10) { if (have) { o = 1 - o; e[1 - o].reset(); have = false; } return; }
		CDMREMB m; m.putData(d); CDMREmbeddedData& in = e[1 - o]; if (!have && in.addData(d, m.getLCSS())) { if (in.getFLCO() == FLCO::GROUP) in.setLC(lc); have = true; }
		m.setLCSS(e[o].getData(d, f & 15)); m.getData(d);
	}
};
struct Session {
	// De serie, la que elige la web. Con aux >= 0 es solo del walkie: no cuenta nada al navegador.
	int aux = -1; uint8_t pre = 0, sl = 1; /* sl: 0 slot 1, 1 slot 2 */ bool byPre = false, all = false; std::atomic<int>* lk = &s_link; uint32_t *good = &s_good, *fall = &s_fall; Rew rIn, rOut; int64_t chk = 0; bool same = true;
	bool alive() { if (aux < 0) return gen == s_gen; if (ms() - chk > 300) { chk = ms(); same = auxSame(aux, n); } return same; }
	Net n; int fd = -1; sockaddr_in to = {}; uint32_t gen;
	int64_t lastTx = 0, lastRx = 0, lastVoice = 0; int step = 0; unsigned fails = 0;
	bool on = false; uint32_t sid = 0; std::string src, dst, ta; CDMREmbeddedData emb; CDMRTA alias{2};
	static int64_t ms() { return esp_timer_get_time() / 1000; }
	bool dmr() const { return isDmr(n.kind); } uint32_t seq = 0, rtSeq = 0; bool heard = false, in = false, asked = false; int64_t t0 = 0;
	const char* mode() const { return n.kind == M17K ? "M17" : n.kind == YSFK ? "YSF" : n.kind == P25K ? "P25" : n.kind == NXDNK ? "NXDN" : n.kind == DSTARK ? "D-Star" : "DMR"; }
	void tx(const void* d, size_t l) { sendto(fd, d, l, 0, (sockaddr*)&to, sizeof to); lastTx = ms(); }
	unsigned nv = 0;
	// Sin Talker Alias se manda el indicativo y el nombre de radioid.net, si se saben; run() lo repite cuando llegan.
	void event() { if (aux >= 0) return; std::string ta = this->ta, c, f; nv = namesVersion(); if (on && ta.empty() && nameGet(src.c_str(), n.kind == NXDNK, c, f)) ta = f.empty() ? c : c + " " + f; char b[200]; int l = snprintf(b, sizeof b, "{\"on\":%s,\"mode\":\"%s\",\"src\":\"%s\",\"dst\":\"%s\",\"ta\":\"%s\"}", on ? "true" : "false", mode(), src.c_str(), dst.c_str(), ta.c_str()); if (l < (int)sizeof b) push(true, b, l); }
	void start(uint32_t id, const std::string& a, const std::string& b) { stop(); on = true; if (aux < 0) rec(1, nullptr); sid = id; src = a; dst = b; ta.clear(); emb.reset(); lastVoice = ms(); act(src.c_str(), dst.c_str(), nullptr, true); event(); }
	void stop() { if (!on) return; on = false; if (out) { out = false; outF(DT_TERMINATOR_WITH_LC, nullptr); } act("", "", nullptr, false); event(); }
	void voice(const uint8_t* d, size_t l) { lastVoice = ms(); if (aux >= 0) return; uint8_t b[160]; if (dmr()) rec(1, d); b[0] = dmr() ? DMRK : n.kind; memcpy(b + 1, d, l); push(false, b, l + 1); }
	bool open() {
		addrinfo h = {}, *r = nullptr; h.ai_family = AF_INET; h.ai_socktype = SOCK_DGRAM; netDns(); if (getaddrinfo(n.host, nullptr, &h, &r) != 0 || !r) return false;
		to = *(sockaddr_in*)r->ai_addr; to.sin_port = htons(n.kind == ODTPK ? 54006 : n.port); freeaddrinfo(r); fd = socket(AF_INET, SOCK_DGRAM, 0); if (fd < 0) return false;
		if (connect(fd, (sockaddr*)&to, sizeof to) != 0) { ::close(fd); fd = -1; return false; }   // solo se aceptan datos de ese servidor
		timeval tv = {0, 20000}; setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); lastRx = ms(); return true;
	}
	int64_t lastPoll = 0;      // aparte de lo que se habla: hay que saludar tambien durante una transmision, o el servidor calla y se da por caido
	void nx17(char op) { char b[18]; snprintf(b, sizeof b, "NXDN%c%-10.10s", op, n.call); b[15] = n.tg >> 8; b[16] = n.tg; tx(b, 17); }
	void hello() {
		uint8_t b[320]; lastPoll = ms();
		if (n.kind == M17K) { std::string c = std::string(n.call) + "        "; c = c.substr(0, 8) + "L"; memcpy(b, "CONN", 4); M17::encodeCallsign(c, b + 4); b[10] = n.module; tx(b, 11); }
		else if (n.kind == YSFK) { snprintf((char*)b, 15, "YSFP%-10.10s", n.call); tx(b, 14); }
		else if (n.kind == P25K) { snprintf((char*)b, 12, "%c%-10.10s", 0xF0, n.call); tx(b, 11); }
		else if (n.kind == NXDNK) nx17('P');
		else if (n.kind == DSTARK) dsHello();
		else if (n.kind == ODTPK) { le4(b, strstr(n.host, "brandmeister") ? person() : n.id); b[4] = 0x21; memcpy(b + 5, "MMDVM-ESP32", 11); rw(0x0000, b, 16); }
		else { step = 1; memcpy(b, "RPTL", 4); id4(b + 4); tx(b, 8); }
	}
	void bye() {
		uint8_t b[16] = {}; if (fd < 0) return;
		if (n.kind == M17K) { std::string c = std::string(n.call) + "        "; memcpy(b, "DISC", 4); M17::encodeCallsign(c.substr(0, 8) + "L", b + 4); tx(b, 10); }
		else if (n.kind == YSFK) { snprintf((char*)b, 15, "YSFU%-10.10s", n.call); tx(b, 14); }
		else if (n.kind == P25K) { snprintf((char*)b, 12, "%c%-10.10s", 0xF1, n.call); tx(b, 11); }
		else if (n.kind == NXDNK) nx17('U');
		else if (n.kind == DSTARK) dsBye();
		else if (n.kind == ODTPK) rw(0x0001, b, 0);
		else { memcpy(b, "RPTCL", 5); id4(b + 5); tx(b, 9); }
		::close(fd); fd = -1;
	}
	void id4(uint8_t* p) { p[0] = n.id >> 24; p[1] = n.id >> 16; p[2] = n.id >> 8; p[3] = n.id; }
	static void le4(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
	void rw(unsigned type, const uint8_t* p, unsigned l) { uint8_t b[96] = {}; memcpy(b, "REWIND01", 8); b[8] = type; b[9] = type >> 8; bool rt = type >= 0x0910 && type <= 0x0927; b[10] = type >= 0x0910 && type <= 0x0920; le4(b + 12, rt ? ++rtSeq : ++seq); b[16] = l; if (l) memcpy(b + 18, p, l); tx(b, 18 + l); }
	void addTA(const uint8_t* lc) { int k = (lc[0] & 0x3f) - 4; if (k < 0 || k > 3) return; if (k == 0) alias.reset(); if (alias.add(k, lc + 2, 7)) { std::string t = clean((const char*)alias.get(), 31); if (t != ta) { ta = t; act("", "", ta.c_str(), true); event(); } } }
	void rxODTP(uint8_t* b, int l) {
		if (l < 18 || memcmp(b, "REWIND01", 8)) return; unsigned ty = b[8] | b[9] << 8, len = b[16] | b[17] << 8; uint8_t* p = b + 18; if (len > unsigned(l - 18) || ((talking || rf) && ty >= 0x0910)) return;
		if (ty == 0x0002) {              // reto; el segundo sin haber entrado es que no acepta la clave
			in = false; if (asked) { (*lk) = 3; printf("### escucha: %s rechaza (ODTP)\n", n.name); asked = false; lastTx = ms(); fails = 4; return; }
			uint8_t t[128], h[32]; size_t k = strlen(n.pass); if (len > 64) return; memcpy(t, p, len); memcpy(t + len, n.pass, k); mbedtls_sha256(t, len + k, h, 0); asked = true; rw(0x0003, h, 32);
		} else if (ty == 0x0000) { if (in) return; in = true; asked = false; *good = gen; up(); uint8_t s[8]; le4(s, 7); le4(s + 4, n.tg); rw(0x0901, s, 8); if (priv()) { le4(s, 5); le4(s + 4, person()); rw(0x0901, s, 8); } printf("### escucha: ODTP suscrito al TG %u\n", (unsigned)n.tg); }
		else if (ty == 0x0001) { in = false; asked = false; stop(); (*lk) = 1; }
		else if (ty == 0x0911 && len >= 9) { uint32_t d = p[3] << 16 | p[4] << 8 | p[5], a = p[6] << 16 | p[7] << 8 | p[8]; bool pv = (p[0] & 0x3f) == 3; if ((pv ? !(priv() && d == person()) : d != n.tg) || (on && sid == a)) return; start(a, std::to_string(a), "TG " + std::to_string(d)); alias.reset(); outBegin(a, d); }
		else if (ty == 0x0928 && len >= 12) { uint32_t a = p[4] | p[5] << 8 | p[6] << 16, d = p[8] | p[9] << 8 | p[10] << 16; if (d != n.tg && !(priv() && d == person())) return; if (!on || sid != a) { start(a, std::to_string(a), "TG " + std::to_string(d)); alias.reset(); outBegin(a, d); } if (len >= 22 && ta.empty()) { ta = clean((char*)p + 12, 10); if (!ta.empty()) { act("", "", ta.c_str(), true); event(); } } }
		else if (ty == 0x0920 && len >= 27) { if (!on) start(0, "?", "TG " + std::to_string(n.tg)); uint8_t v[33] = {}; memcpy(v, p, 13); v[13] = p[13] & 0xF0; v[19] = p[13] & 0x0F; memcpy(v + 20, p + 14, 13); if (out) outF(0, v); voice(v, 33); }
		else if (ty == 0x0927 && len >= 9 && on) addTA(p);
		else if (ty == 0x0912) stop();
	}
	void up() { if ((*lk) != 2) { printf("### escucha: conectado a %s\n", n.name); (*lk) = 2; } fails = 0; }
	void rxM17(uint8_t* b, int l) {
		if (l == 4 && !memcmp(b, "ACKN", 4)) up(); else if (l == 4 && !memcmp(b, "NACK", 4)) (*lk) = 3;
		else if (l == 10 && !memcmp(b, "PING", 4)) { if (b[4] != 0xFF) { std::string r = M17::decodeCallsign(b + 4) + "        "; if (r[0] != ' ') refl = r.substr(0, 8) + n.module; } std::string c = std::string(n.call) + "        "; memcpy(b, "PONG", 4); M17::encodeCallsign(c.substr(0, 8) + "L", b + 4); tx(b, 10); up(); }
		else if (l == 54 && !memcmp(b, "M17 ", 4)) { if (talking || rf) return; M17::Stream s; if (!M17::parse(b, l, s)) return; if (!on && !s.last) start(s.sid, clean(s.src.c_str(), 12), clean(s.dst.c_str(), 12)); if (!on || s.sid != sid) return; toRf(b, 54); uint8_t v[18]; memcpy(v, b + 18, 2); memcpy(v + 2, b + 36, 16); voice(v, 18); if (s.last) stop(); }
	}
	void rxYSF(uint8_t* b, int l) {
		if (!memcmp(b, "YSFP", 4)) up();
		else if (l == 155 && !memcmp(b, "YSFD", 4) && !talking && !rf) { std::string a = clean((char*)b + 14, 10); bool eot = b[34] & 1; if (!on && !eot) start(0, a, clean((char*)b + 24, 10)); if (!on || a != src) return; toRf(b, 155); voice(b + 35, 120); if (eot) stop(); }
	}
	// ---- P25: la red lleva 18 registros (0x62 a 0x73) de una trama IMBE de 11 bytes, y 0x80 al final. A la web van de tres en tres.
	uint8_t hv[99]; int hn = 0; uint32_t p25D = 0, uid = 0; bool enc = false; int64_t hT = 0;
	static int p25Off(int k) { static const uint8_t o[9] = {10, 1, 5, 5, 5, 5, 5, 5, 4}; return o[k % 9]; }
	void flush() { if (hn && on) voice(hv, hn); hn = 0; }
	void p25In(const uint8_t* b, int l, bool radio) {
		int k = b[0] - 0x62; if (k < 0 || k > 17 || l < p25Off(k) + 11) return; int64_t t = ms(); if (t - hT > 1000) { hn = 0; p25D = n.tg; } hT = t;
		if (k == 3) p25D = b[1] << 16 | b[2] << 8 | b[3]; if (k == 14 && on) enc = b[1] && b[1] != 0x80;      // cifrado: se ve quien habla, sin ruido
		if (hn > 88) { memmove(hv, hv + 11, 88); hn = 88; } memcpy(hv + hn, b + p25Off(k), 11); hn += 11;
		if (k == 4) { uint32_t a = b[1] << 16 | b[2] << 8 | b[3]; if (!on || a != sid) { start(a, std::to_string(a), "TG " + std::to_string(p25D)); rf = radio; enc = false; } }
		if (!on) return; if (enc) { hn = 0; lastVoice = t; } else if (hn >= 33) flush();
	}
	void rxP25(uint8_t* b, int l) { if (b[0] == 0xF0) return up(); if (talking || rf) return; if (b[0] >= 0x62 && b[0] <= 0x80) toRf(b, l); if (b[0] == 0x80) { flush(); stop(); } else p25In(b, l, false); }
	void rec80() { uint8_t b[17] = {0x80}; tx(b, 17); }
	void p25Tx(const uint8_t* v) {
		static const uint8_t H[18][3] = {{}, {}, {}, {}, {}, {0xF0, 0x9D, 0x6A}, {0x19, 0xD4, 0x26}, {0xE0, 0xEB, 0x7B}, {}, {}, {}, {}, {}, {}, {0x80, 0, 0}, {0xAC, 0xB8, 0xA4}, {0x9B, 0xDC, 0x75}, {}};
		uint8_t b[22] = {}; int k = txK, q = k % 9, l = q == 0 ? 22 : q == 1 ? 14 : q == 8 ? 16 : 17; b[0] = 0x62 + k; if (q == 0) { static const uint8_t c[9] = {2, 2, 0x0C, 0x0B, 0x12, 0x64, 0, 0, 0x80}; memcpy(b + 1, c, 9); } else if (q == 8) b[3] = 2; else b[l - 1] = 2;
		if (q > 1 && q < 8) memcpy(b + 1, H[k], 3); if (k == 3 || k == 4) { uint32_t i = k == 3 ? n.tg : uid; b[1] = i >> 16; b[2] = i >> 8; b[3] = i; } memcpy(b + p25Off(k), v, 11); tx(b, l); txK = (k + 1) % 18;
	}
	// ---- NXDN: "NXDND", origen, destino, marcas y 33 bytes: LICH, SACCH y dos mitades de 14 (dos AMBE+2 de 49 bits o un FACCH1).
	void icom(const uint8_t* d) { uint8_t p[102] = {'I', 'C', 'O', 'M', 1, 1, 8, 0xE0}; p[37] = 0x23; p[38] = (d[0] >> 4 & 3) == NXDN_LICH_USC_SACCH_NS ? 0x1C : 0x10; p[39] = 0x21; memcpy(p + 40, d, 33); toRf(p, sizeof p); }
	void nxVoice(const uint8_t* d) { int o = d[0] >> 2 & 3; if (enc || o == NXDN_LICH_STEAL_FACCH) lastVoice = ms(); else if (o == NXDN_LICH_STEAL_NONE) voice(d + 5, 28); else voice(d + (o == NXDN_LICH_STEAL_FACCH1_1 ? 19 : 5), 14); }
	void rxNXDN(uint8_t* b, int l) {
		if (l == 17 && !memcmp(b, "NXDNP", 5)) return up(); if (l != 43 || memcmp(b, "NXDND", 5) || talking || rf) return;
		const uint8_t* d = b + 10; int u = d[0] >> 4 & 3, ty = d[5] & 0x3F; uint32_t a = b[5] << 8 | b[6], g = b[7] << 8 | b[8]; if (u == NXDN_LICH_USC_UDCH) return; icom(d); bool ns = u == NXDN_LICH_USC_SACCH_NS;
		if (ns && ty == NXDN_MESSAGE_TYPE_TX_REL) return stop(); if (ns && ty != NXDN_MESSAGE_TYPE_VCALL) return;
		if (!on || sid != a) { start(a, std::to_string(a), ((b[9] & 1) ? "TG " : "") + std::to_string(g)); enc = false; } if (ns) { enc = d[12] >> 6; lastVoice = ms(); } else nxVoice(d);
	}
	// type: 1 cabecera, 8 final, 0 voz; k, que cuarto del mensaje lleva
	void nxTx(uint8_t type, const uint8_t* v, uint32_t a, unsigned k) {
		uint8_t b[43] = {'N', 'X', 'D', 'N', 'D'}, *d = b + 10, m[22] = {uint8_t(type ? type : 1), 0, 0x20, uint8_t(a >> 8), uint8_t(a), uint8_t(n.tg >> 8), uint8_t(n.tg)}; memcpy(b + 5, m + 3, 4); b[9] = 1 | (type == 1 ? 4 : type == 8 ? 8 : 0); CNXDNSACCH s; s.setRAN(1);
		if (type) { d[0] = 0x81; s.setStructure(NXDN_SR_SINGLE); s.setData(SACCH_IDLE); s.getRaw(d + 1); CNXDNFACCH1 f; f.setData(m); f.getRaw(d + 5); f.getRaw(d + 19); }
		else { d[0] = 0xAC; k &= 3; uint8_t q[3] = {}; CNXDNLayer3 y; y.setData(m, 22); y.encode(q, 18, 18 * k); s.setStructure(3 - k); s.setData(q); s.getRaw(d + 1); memcpy(d + 5, v, 28); }
		tx(b, 43);
	}
	void rfNXDN(uint8_t* d) {
		int u = d[0] >> 4 & 3, ty = d[5] & 0x3F; if (u == NXDN_LICH_USC_UDCH) return;
		if (u == NXDN_LICH_USC_SACCH_NS) { uint32_t a = d[8] << 8 | d[9]; if (ty == NXDN_MESSAGE_TYPE_VCALL) { if (!on || a != sid) { start(a, std::to_string(a), "TG " + std::to_string(n.tg)); rf = true; enc = d[12] >> 6; } nxTx(1, nullptr, a, 0); lastVoice = ms(); } else if (ty == NXDN_MESSAGE_TYPE_TX_REL && on) { nxTx(8, nullptr, sid, 0); rfEnd(); } return; }
		if (!on) return; if ((d[0] >> 2 & 3) == NXDN_LICH_STEAL_NONE) nxTx(0, d + 5, sid, 3 - (d[1] >> 6)); else { uint8_t b[43] = {'N', 'X', 'D', 'N', 'D', uint8_t(sid >> 8), uint8_t(sid), uint8_t(n.tg >> 8), uint8_t(n.tg), 1}; memcpy(b + 10, d, 33); tx(b, 43); } nxVoice(d);
	}
	// ---- D-Star. El puerto dice el protocolo: 30051 DCS, 30001 DExtra (XRF) y 20001 DPlus (REF). DPlus es DExtra con dos bytes delante.
	bool dcs() const { return n.port == 30051; } bool dplus() const { return n.port == 20001; }
	uint8_t dh[41] = {}; uint32_t dsN = 0; char dt[21] = {}; uint8_t db[6]; bool db0 = false;      // cabecera en curso, contador de DCS, texto del canal lento
	static void pad(uint8_t* d, const std::string& s, unsigned l) { memset(d, ' ', l); memcpy(d, s.data(), s.size() < l ? s.size() : l); }
	std::string dsRef() const { std::string s = n.opt[0] ? n.opt : n.name; s = s.substr(0, s.find(' ')); return s.substr(0, 7); }      // DCS001, XRF757, REF030
	static const char DSM = 'B';                       // modulo propio, el mismo que en MMDVM.ini
	void me8(uint8_t* d, char m) const { pad(d, n.call, 7); d[7] = m; } void ref8(uint8_t* d) const { pad(d, dsRef(), 7); d[7] = n.module; }
	void dsLink(char m) {      // m: modulo del reflector, o espacio para despedirse
		uint8_t b[519] = {}; pad(b, n.call, 8); b[7] = ' '; b[8] = DSM; b[9] = m; if (!dcs()) { tx(b, 11); return; }
		pad(b + 11, dsRef(), 7); b[18] = m == ' ' ? 0 : ' '; if (m != ' ') strcpy((char*)b + 19, "MMDVMHost ESP32"); tx(b, m == ' ' ? 19 : 519);
	}
	void dsHello() {
		static const uint8_t c[5] = {5, 0, 0x18, 0, 1}, p[3] = {3, 0x60, 0}; bool up = (*lk) == 2;
		if (dplus()) return up ? tx(p, 3) : tx(c, 5); if (!up) return dsLink(n.module);
		uint8_t b[17]; me8(b, DSM); b[8] = 0; ref8(b + 9); tx(b, dcs() ? 17 : 9);
	}
	void dsBye() { static const uint8_t c[5] = {5, 0, 0x18, 0, 0}; for (int i = 0; i < 2; i++) if (dplus()) tx(c, 5); else dsLink(' '); }
	// Los REF piden darse de alta antes en su servidor, con un indicativo registrado en D-Star. Vale para esta IP unas horas.
	void dsAuth() {
		static int64_t last = 0; if (!dplus() || !strstr(n.host, "dstargateway.org") || (last && ms() - last < 4 * 3600000LL)) return;
		addrinfo h = {}, *r = nullptr; h.ai_family = AF_INET; h.ai_socktype = SOCK_STREAM; netDns(); if (getaddrinfo("auth.dstargateway.org", "20001", &h, &r) != 0 || !r) return; int s = socket(AF_INET, SOCK_STREAM, 0);
		if (s >= 0) { timeval w = {5, 0}; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &w, sizeof w); setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &w, sizeof w); uint8_t b[256]; memset(b, ' ', 56); b[0] = 0x38; b[1] = 0xC0; b[2] = 1; b[3] = 0; memcpy(b + 4, n.call, strlen(n.call) < 8 ? strlen(n.call) : 8); memcpy(b + 12, "DV019999", 8); memcpy(b + 28, "W7IB2", 5); memcpy(b + 40, "DHS0257", 7);
			unsigned got = 0; int k; int64_t t = ms(); if (connect(s, r->ai_addr, r->ai_addrlen) == 0 && send(s, b, 56, 0) == 56) while (ms() - t < 8000 && (k = recv(s, b, sizeof b, 0)) > 0) got += k; if (got) last = ms(); printf("### escucha: alta en D-Star, %u bytes\n", got); ::close(s); }
		freeaddrinfo(r); lastRx = ms();
	}
	void dsText(int q, const uint8_t* s) {      // canal lento: bloques de 6 bytes en dos tramas; 0x40 a 0x43 son el mensaje de 20 letras
		if (q == 0) { db0 = false; return; } if (q & 1) { for (int i = 0; i < 3; i++) db[i] = s[i] ^ "\x70\x4F\x93"[i]; db0 = true; return; } if (!db0) return; db0 = false; for (int i = 0; i < 3; i++) db[3 + i] = s[i] ^ "\x70\x4F\x93"[i];
		if ((db[0] & 0xFC) != 0x40) return; int k = db[0] & 3; for (int i = 0; i < 5; i++) dt[5 * k + i] = db[1 + i] >= 32 && db[1 + i] < 127 ? db[1 + i] : ' '; if (k != 3) return;
		for (char& c : dt) if (!c && &c < dt + 20) return; std::string t = clean(dt, 20); if (!t.empty() && t != ta) { ta = t; act("", "", ta.c_str(), true); event(); }
	}
	void dsHead(uint32_t id, const uint8_t* h, bool radio) {      // empieza una transmision; al walkie, con los repetidores a su nombre
		std::string a = clean((char*)h + 27, 8), z = clean((char*)h + 35, 4); start(id, z.empty() ? a : a + "/" + z, dsRef() + " " + n.module); rf = radio; hn = 0; memset(dt, 0, sizeof dt); db0 = false; if (radio || rs < 0) return;
		uint8_t p[49] = {'D', 'S', 'R', 'P', 0x20, uint8_t(id >> 8), uint8_t(id)}; memcpy(p + 8, h, 39); p[8] = p[9] = p[10] = 0; me8(p + 11, DSM); me8(p + 19, 'G'); CCRC::addCCITT161(p + 8, 41); toRf(p, 49);
	}
	void dsData(uint32_t id, uint8_t q, const uint8_t* d, bool radio) {
		if (!on || id != sid) return; bool end = q & 0x40; if (!radio) { uint8_t p[21] = {'D', 'S', 'R', 'P', 0x21, uint8_t(id >> 8), uint8_t(id), q}; memcpy(p + 9, d, 12); toRf(p, 21); }
		lastVoice = ms(); if (!end) { dsText(q & 0x1F, d + 9); memcpy(hv + hn, d, 9); hn += 9; } if (hn >= 27 || end) flush(); if (end && !radio) stop();
	}
	bool dsMine(const uint8_t* h) const {      // uno de los dos repetidores es el reflector con su modulo; G es la pasarela
		bool ok = false; for (int o : {3, 11}) { if (memcmp(h + o, "REF", 3) && memcmp(h + o, "XRF", 3) && memcmp(h + o, "XLX", 3) && memcmp(h + o, "URF", 3) && memcmp(h + o, "DCS", 3)) continue; char m = h[o + 7]; if (m == n.module) ok = true; else if (m != 'G') return false; } return ok;
	}
	void rxDS(uint8_t* b, int l) {
		if (dplus()) {
			if (l == 5 && !memcmp(b, "\x05\x00\x18\x00", 4)) { if (b[4] == 1) { uint8_t g[28] = {0x1C, 0xC0, 4, 0}; memcpy(g + 4, n.call, strnlen(n.call, 8)); memcpy(g + 20, "DV019999", 8); tx(g, 28); } else { stop(); (*lk) = 1; } return; }
			if (l == 8 && b[0] == 8 && b[1] == 0xC0) { if (!memcmp(b + 4, "OK", 2)) up(); else { (*lk) = 3; printf("### escucha: %s rechaza (%.4s)\n", n.name, (char*)b + 4); } return; } if (l < 29) return; b += 2; l -= 2;
		} else if (l == 14) { if (!memcmp(b + 10, "ACK", 3)) up(); else if (!memcmp(b + 10, "NAK", 3)) { (*lk) = 3; printf("### escucha: %s rechaza\n", n.name); } return; }
		if (talking || rf || (*lk) != 2) return;
		if (dcs()) { if (l < 58 || memcmp(b, "0001", 4)) return; uint32_t id = b[43] << 8 | b[44]; if (!on && (b[45] & 0x40)) return; if (!on || id != sid) dsHead(id, b + 4, false); return dsData(id, b[45], b + 46, false); }
		if (l < 27 || memcmp(b, "DSVT", 4)) return; uint32_t id = b[12] << 8 | b[13];
		if (b[4] == 0x10 && l >= 56) { const uint8_t* h = b + 15; if (on && id == sid) return; if (dplus() && !dsMine(h)) return; dsHead(id, h, false); }      // un REF manda todos sus modulos
		else if (b[4] == 0x20) dsData(id, b[14], b + 15, false);
	}
	void dsTx(uint32_t id, int q, const uint8_t* d) {      // q < 0: la cabecera
		uint8_t b[102] = {}, *p = b + 2; if (dcs()) { if (q < 0) { dsN = 0; return; } memcpy(p, "0001", 4); memcpy(p + 4, dh, 39); p[43] = id >> 8; p[44] = id; p[45] = q; memcpy(p + 46, d, 12); p[58] = dsN; p[59] = dsN >> 8; p[60] = dsN >> 16; dsN++; p[61] = 1; p[63] = 0x21; tx(p, 100); return; }
		memcpy(p, "DSVT", 4); p[8] = 0x20; p[10] = 1; p[11] = 2; p[12] = id >> 8; p[13] = id; int l;
		if (q < 0) { p[4] = 0x10; p[14] = 0x80; memcpy(p + 15, dh, 41); l = 56; } else { p[4] = 0x20; p[14] = q; memcpy(p + 15, d, 12); l = 27; if (dplus() && (q & 0x40)) { memcpy(p + 15, "\x55\xC8\x7A\x55\x55\x55\x55\x55\x55\x55\x55\x55\x25\x1A\xC6", 15); l = 30; } }
		if (!dplus()) { for (int i = 0; i < (q < 0 ? 3 : 1); i++) tx(p, l); return; } b[0] = l + 2; b[1] = 0x80; for (int i = 0; i < (q < 0 ? 3 : 1); i++) tx(b, l + 2);
	}
	void dsSend(uint32_t id, const uint8_t* my) { memset(dh, 0, 3); ref8(dh + 3); me8(dh + 11, DSM); memcpy(dh + 19, "CQCQCQ  ", 8); memcpy(dh + 27, my, 12); CCRC::addCCITT161(dh, 41); dsTx(id, -1, nullptr); }
	void dsVoice(const uint8_t* v, bool end) {      // lo que se habla desde el navegador, con el texto en el canal lento
		static const char T[21] = "MMDVMHost ESP32 web "; uint8_t d[12]; int q = txK % 21; memcpy(d, v, 9);
		if (end) memset(d + 9, 0x55, 3); else if (q == 0) memcpy(d + 9, "\x55\x2D\x16", 3); else if (q > 8) memcpy(d + 9, "\x16\x29\xF5", 3);
		else { int k = (q - 1) / 2; uint8_t m[6] = {uint8_t(0x40 | k)}; memcpy(m + 1, T + 5 * k, 5); for (int i = 0; i < 3; i++) d[9 + i] = m[i + (q & 1 ? 0 : 3)] ^ "\x70\x4F\x93"[i]; }
		dsTx(txId & 0xFFFF, end ? q | 0x40 : q, d); txK = (q + 1) % 21;
	}
	void rfDS(uint8_t* b, int l) {
		if (l < 21 || memcmp(b, "DSRP", 4)) return; uint32_t id = b[5] << 8 | b[6];
		if (b[4] == 0x20 && l >= 49) { if (on && id == sid) return; dsHead(id, b + 8, true); dsSend(id, b + 35); }
		else if (b[4] == 0x21 && on && id == sid) { dsTx(id, b[7] & 0x5F, b + 9); dsData(id, b[7], b + 9, true); if (b[7] & 0x40) rfEnd(); }
	}
	void rxDMR(uint8_t* b, int l) {
		uint8_t o[320];
		if (l >= 6 && !memcmp(b, "MSTNAK", 6)) { printf("### escucha: %s rechaza (paso %d)\n", n.name, step); if (step >= 2) (*lk) = 3; step = 0; fails++; lastTx = ms(); stop(); }
		else if (l >= 5 && !memcmp(b, "MSTCL", 5)) { step = 0; stop(); lastTx = ms(); }
		else if (l >= 6 && !memcmp(b, "RPTACK", 6)) {      // urfd confirma sin repetir el ID
			if (step == 1) { if (l < 10) return; uint8_t t[4 + 64]; size_t p = strlen(n.pass); memcpy(t, b + 6, 4); memcpy(t + 4, n.pass, p); memcpy(o, "RPTK", 4); id4(o + 4); mbedtls_sha256(t, 4 + p, o + 8, 0); step = 2; tx(o, 40); }
			else if (step == 2) { char c[310]; memset(c, 0, sizeof c); memcpy(c, "RPTC", 4); id4((uint8_t*)c + 4); snprintf(c + 8, sizeof c - 8, "%-8.8s%09u%09u%02u%02u%8.8s%9.9s%03d%-20.20s%-19.19s%c%-124.124s%-40.40s%-40.40s", n.call, 433000000u, 433000000u, 1u, 1u, "0.000000", "00.000000", 0, "", "Escucha", '4', "", "20250828", "MMDVM_MMDVM_HS_Hat"); step = 3; tx(c, 302); }
			else if (step == 3) { if (n.opt[0]) { memcpy(o, "RPTO", 4); id4(o + 4); size_t p = strlen(n.opt); memcpy(o + 8, n.opt, p); step = 4; tx(o, 8 + p); } else { step = 5; up(); } }
			else if (step == 4) { step = 5; up(); }
		}
		else if (l >= 53 && !memcmp(b, "DMRD", 4) && step >= 4 && !talking && !rf) {
			uint8_t f = b[15]; { uint32_t d = b[8] << 16 | b[9] << 8 | b[10]; if (n.tg && ((f & 0x40) ? !rfSrc || d != rfSrc : d != n.tg)) return; } uint32_t a = b[5] << 16 | b[6] << 8 | b[7], d = b[8] << 16 | b[9] << 8 | b[10], id = b[16] << 24 | b[17] << 16 | b[18] << 8 | b[19]; const uint8_t* v = b + 20; if (!on || id == sid) rfRaw(b, l);
			if (f & 0x20) { if ((f & 15) == 2 && on && id == sid) stop(); return; }
			if (!on) start(id, std::to_string(a), ((f & 0x40) ? "" : "TG ") + std::to_string(d)); if (id != sid) return;
			voice(v, 33);
			if (!(f & 0x10)) { CDMREMB e; e.putData(v); if (emb.addData(v, e.getLCSS()) && emb.isValid()) { uint8_t r[9]; if (emb.getRawData(r)) addTA(r); emb.reset(); } }
		}
	}
	// ---- radio: con un modem configurado hace de pasarela de MMDVMHost por los puertos internos
	int rs = -1; sockaddr_in rto = {}; bool rf = false, out = false; uint32_t home = 0, rfSrc = 0; Hbp ho;
	void rOpen() {
		if (!modemOn() || (dmr() && !pre)) return; int lp = dmr() ? 62041 + aux : n.kind == YSFK ? WX_PORT : n.kind == P25K ? P25_PORT + aux + 1 : n.kind == NXDNK ? 14020 : n.kind == DSTARK ? 20010 : 17010, rp = dmr() ? 62032 : n.kind == YSFK ? 3200 : n.kind == P25K ? 32010 : n.kind == NXDNK ? 14021 : n.kind == DSTARK ? 20011 : 17011; sockaddr_in a = {}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); rto = a; a.sin_port = htons(lp); rto.sin_port = htons(rp);
		rs = socket(AF_INET, SOCK_DGRAM, 0); if (rs >= 0 && bind(rs, (sockaddr*)&a, sizeof a) != 0) { ::close(rs); rs = -1; } if (rs < 0) { printf("### modem: no puedo unir la red\n"); return; }
		if (n.kind == P25K) s_p25Tg[aux + 1] = n.tg; byPre = pre < DEFR && !all; if (dmr()) { s_route[sl][pre] = lp; if (all) s_route[sl][DEFR] = lp; }      // all: sin ninguna red sin prefijo, la de la web hace de tal
	}
	void rClose() { if (rs < 0) return; if (n.kind == P25K) s_p25Tg[aux + 1] = 0; if (dmr()) { uint16_t p = ntohs(rport()); for (auto& x : s_route[sl]) x.compare_exchange_strong(p, 0), p = ntohs(rport()); s_lastP[sl].compare_exchange_strong(p, 0); } ::close(rs); rs = -1; }
	uint16_t rport() { return htons(62041 + aux); }
	void toRf(uint8_t* d, size_t l) { if (rs < 0) return; if (n.kind == YSFK) { wiresxToRf(d, l); return; } int fd = rs; if (dmr()) { fd = s_hub; if (fd < 0 || !air(sl, this, 0)) return; d[15] = (d[15] & 0x7F) | sl << 7; } if (n.kind == P25K) { fd = s_p25; if (fd < 0 || !air(2, this, 0)) return; } sendto(fd, d, l, 0, (sockaddr*)&rto, sizeof rto); }
	uint32_t shown(uint32_t d) const { return byPre && d < PRE ? pre * PRE + d : d; }      // el TG como lo tiene el walkie
	void rfRaw(const uint8_t* b, int l) { if (rs < 0 || l < 53 || l > 55) return; uint8_t p[55] = {}; memcpy(p, b, l); p[15] |= 0x80; uint32_t d = dst3(p); if (!(p[15] & 0x40) && shown(d) != d) rIn.go(p, shown(d)); toRf(p, l); }
	void outF(uint8_t ty, const uint8_t* v) { uint8_t p[55]; ho.make(p, ty, v, n.id); toRf(p, sizeof p); }
	void outBegin(uint32_t a, uint32_t d) { if (rs < 0) return; bool pv = d == person(); ho.begin(a, pv ? d : shown(d), pv); out = true; for (int i = 0; i < 2; i++) outF(DT_VOICE_LC_HEADER, nullptr); }
	void act(const char* a, const char* b, const char* t, bool o) { if (aux < 0 && rs < 0) netActivity(mode(), dmr() && !modemOn() ? 2 : 0, a, b, t, o); }      // con modem ya lo apunta MMDVMHost
	// Cambiar de TG: lo pide la radio al pulsar en otro, y vuelve al elegido al hablar desde el navegador.
	void tune(uint32_t d) { if (d == n.tg) return; if (n.kind == ODTPK) { uint8_t s[8]; le4(s, 7); le4(s + 4, n.tg); rw(0x0902, s, 8); le4(s + 4, d); rw(0x0901, s, 8); } printf("### radio: TG %u\n", (unsigned)d); n.tg = d; }
	void rfEnd() { if (!rf) return; if (n.kind == ODTPK) for (int i = 0; i < 3; i++) { if (i) vTaskDelay(pdMS_TO_TICKS(20)); rw(0x0912, nullptr, 0); } stop(); rf = false; }
	void rfDMR(uint8_t* b) {
		if (prefixed(b)) { byPre = true; rOut.go(b, dst3(b) % PRE); } else if (!(b[15] & 0x40)) byPre = false; air(sl, this, 10000);
		uint8_t f = b[15], ty = f & 15; bool pv = f & 0x40, dat = f & 0x20; uint32_t a = b[5] << 16 | b[6] << 8 | b[7], d = b[8] << 16 | b[9] << 8 | b[10], id = b[16] << 24 | b[17] << 16 | b[18] << 8 | b[19]; bool raw = n.kind == DMRK, eot = dat && ty == DT_TERMINATOR_WITH_LC, head = dat && ty == DT_VOICE_LC_HEADER;
		if (!raw && ((pv && !(d == 9990 && strstr(n.host, "brandmeister"))) || (!pv && d == 4000))) return; rfSrc = a;
		if ((head || !dat) && (!on || id != sid)) {
			if (n.tg && d != 4000 && (!pv || !raw)) tune(d); start(id, std::to_string(a), (pv ? "" : "TG ") + std::to_string(d)); rf = s_keyed = true;
			if (!raw) { uint8_t h[12] = {uint8_t(pv ? 3 : 0), 0, 0, b[8], b[9], b[10], b[5], b[6], b[7]}; rw(0x0911, h, 12); }
		}
		if (raw) { id4(b + 11); b[15] |= 0x80; tx(b, 55); } else if (!dat) { uint8_t v[27]; pack(v, b + 20); rw(0x0920, v, 27); }
		if (!dat && on) voice(b + 20, 33); if (eot) rfEnd();
	}
	void rfPump() {
		uint8_t b[200]; int l; while (rs >= 0 && (l = recv(rs, b, sizeof b, MSG_DONTWAIT)) > 0) {
			if ((*lk) != 2 || talking || (on && !rf)) continue;
			if (dmr()) { if (l == 55 && !memcmp(b, "DMRD", 4)) rfDMR(b); }
			else if (n.kind == YSFK) { if (l != 155 || memcmp(b, "YSFD", 4)) continue; bool e = b[34] & 1; if (!on && e) continue; if (!on) { start(0, clean((char*)b + 14, 10), clean((char*)b + 24, 10)); rf = true; } char c[11]; snprintf(c, sizeof c, "%-10.10s", n.call); memcpy(b + 4, c, 10); tx(b, 155); voice(b + 35, 120); if (e) rfEnd(); }
			else if (n.kind == P25K) { if (l < 14 || b[0] < 0x62 || b[0] > 0x80) continue; air(2, this, 10000); if (b[0] == 0x65) { b[1] = n.tg >> 16; b[2] = n.tg >> 8; b[3] = n.tg; } tx(b, l); if (b[0] == 0x80) { flush(); rfEnd(); } else p25In(b, l, true); }      // siempre al TG del reflector elegido
			else if (n.kind == NXDNK) { if (l == 102 && !memcmp(b, "ICOM", 4)) rfNXDN(b + 40); }
			else if (n.kind == DSTARK) rfDS(b, l);
			else { if (l != 54 || memcmp(b, "M17 ", 4)) continue; if (!memcmp(b + 4 + 2, "\xFF\xFF\xFF\xFF\xFF\xFF", 6)) M17::encodeCallsign(refl, b + 6); uint16_t c = M17::crc(b, 52); b[52] = c >> 8; b[53] = c; M17::Stream s; if (!M17::parse(b, l, s) || (!on && s.last)) continue; if (!on || s.sid != sid) { start(s.sid, clean(s.src.c_str(), 12), clean(s.dst.c_str(), 12)); rf = true; } tx(b, 54); uint8_t v[18]; memcpy(v, b + 18, 2); memcpy(v + 2, b + 36, 16); voice(v, 18); if (s.last) rfEnd(); }
		}
	}
	static void pack(uint8_t* a, const uint8_t* v) { memcpy(a, v, 13); a[13] = (v[13] & 0xF0) | (v[19] & 0x0F); memcpy(a + 14, v + 20, 13); }
	uint32_t person() const { return n.id > 16777215 ? n.id / 100 : n.id; }      // el DMR ID sin el sufijo
	// ---- transmitir: solo con lo que llega de un navegador que mantiene pulsado el PTT
	bool talking = false; uint8_t txK = 0; uint32_t txId = 0; int64_t txT0 = 0, txLast = 0; Hbp txH;
	bool priv() const { return home == 9990 && strstr(n.host, "brandmeister"); }                // en BM el eco es llamada privada
	void hbp(uint8_t ty, const uint8_t* ambe) { uint8_t p[55]; txH.make(p, ty, ambe, n.id); tx(p, sizeof p); }
	std::string refl = "ALL";      // destino en M17: el reflector y su modulo, que dice el en su PING. Con @ALL, urfd tira la trama.
	uint16_t txFn = 0; bool hasEnd = false; uint8_t endF[120];
	void m17(const uint8_t* v, bool last) { uint8_t b[M17::PACKET_LENGTH]; M17::build(b, uint16_t(txId), n.call, refl, txFn, last, v); txFn = (txFn + 1) & 0x7FFF; tx(b, sizeof b); }
	void ysf(const uint8_t* v, bool last) { uint8_t b[155] = {}; snprintf((char*)b, 35, "YSFD%-10.10s%-10.10s%-10.10s", n.call, n.call, "ALL"); b[34] = (txK++ & 0x7F) << 1 | last; memcpy(b + 35, v, 120); tx(b, 155); }
	void txBegin() {
		if (talking || on || (*lk) != 2 || (dmr() && !home) || (isNum(n.kind) && !uid)) return; if (n.tg) tune(home); if (!dmr()) { talking = true; txK = 0; txFn = 0; txId = esp_random(); txT0 = txLast = ms(); hasEnd = false;
			if (n.kind == NXDNK) nxTx(1, nullptr, uid, 0); if (n.kind == DSTARK) { txId &= 0xFFFF; uint8_t y[12]; pad(y, n.call, 8); memcpy(y + 8, "WEB ", 4); dsSend(txId, y); } if (isNum(n.kind)) netActivity(mode(), 0, std::to_string(uid).c_str(), ("TG " + std::to_string(n.tg)).c_str(), nullptr, true); else netActivity(mode(), 0, n.call, n.kind == M17K ? refl.c_str() : n.kind == DSTARK ? (dsRef() + " " + n.module).c_str() : "ALL", nullptr, true); printf("### PTT: %s\n", n.name); return; }
		talking = s_keyed = true; rec(0, nullptr); txT0 = txLast = ms(); uint32_t f = person(); txH.begin(f, home, priv());
		if (n.kind == ODTPK) { uint8_t h[12] = {uint8_t(priv() ? 3 : 0), 0, 0, uint8_t(home >> 16), uint8_t(home >> 8), uint8_t(home), uint8_t(f >> 16), uint8_t(f >> 8), uint8_t(f)}; rw(0x0911, h, 12); } else for (int i = 0; i < 2; i++) hbp(DT_VOICE_LC_HEADER, nullptr);
		netActivity(mode(), 2, std::to_string(f).c_str(), ("TG " + std::to_string(home)).c_str(), nullptr, true); printf("### PTT: TG %u\n", (unsigned)home);
	}
	void txVoice(const uint8_t* v) {
		if (!talking) return; txLast = ms(); if (n.kind == M17K) return m17(v, false); if (n.kind == YSFK) return ysf(v, false); if (n.kind == P25K) { for (int i = 0; i < 3; i++) p25Tx(v + 11 * i); return; } if (n.kind == NXDNK) return nxTx(0, v, uid, txK++); if (n.kind == DSTARK) { for (int i = 0; i < 3; i++) dsVoice(v + 9 * i, false); return; } rec(0, v); if (n.kind != ODTPK) return hbp(0, v);
		uint8_t a[27]; pack(a, v); rw(0x0920, a, 27);
	}
	void txEnd() {
		if (!talking) return; talking = false; if (n.kind == M17K) { static const uint8_t q[16] = {1, 0, 9, 0x43, 0x9c, 0xe4, 0x21, 8, 1, 0, 9, 0x43, 0x9c, 0xe4, 0x21, 8}; m17(q, true); } else if (n.kind == YSFK) { if (hasEnd) ysf(endF, true); } else if (n.kind == P25K) { while (txK % 9) p25Tx(P25_NULL_IMBE); rec80(); } else if (n.kind == NXDNK) nxTx(8, nullptr, uid, 0); else if (n.kind == DSTARK) dsVoice((const uint8_t*)"\x9E\x8D\x32\x88\x26\x1A\x3F\x61\xE8", true); else if (n.kind == ODTPK) for (int i = 0; i < 3; i++) { if (i) vTaskDelay(pdMS_TO_TICKS(20)); rw(0x0912, nullptr, 0); } else hbp(DT_TERMINATOR_WITH_LC, nullptr);
		netActivity(mode(), dmr() ? 2 : 0, "", "", nullptr, false); printf("### PTT: fin, %d ms\n", (int)(ms() - txT0));
	}
	void txPump() {
		if (aux >= 0) return; TxMsg q; while (xQueueReceive(s_txq, &q, 0) == pdTRUE) { if (q.op == 1) txBegin(); else if (q.op == 2) txVoice(q.d); else if (q.op == 4) { memcpy(endF, q.d, 120); hasEnd = true; } else txEnd(); }
		if (talking && ms() - txLast > 1500) txEnd();                       // el navegador se ha ido
		if (talking && ms() - txT0 > 180000) { txEnd(); push(true, "{\"tx\":\"Cortado: 3 minutos seguidos\"}", 37); }
		s_busy = on; s_txOn = talking;
	}
	// PTT breve y en silencio con el ID del usuario, para que la red enlace el TG. Solo cuando lo pulsa el.
	void kick() {
		if (n.kind != DMRK || step < 5 || !home || on || talking) return; txBegin(); int64_t t = ms();
		for (int i = 0; i < 6; i++) { hbp(0, DMR_SILENCE_DATA + 2); t += 60; int64_t w = t - ms(); if (w > 0) vTaskDelay(pdMS_TO_TICKS(w)); } txEnd();
	}
	// Al dejar un TG (otro canal o desconectar): llamada corta al 4000, que suelta en el servidor los TG que se quedan puestos al hablar.
	// Solo si se ha hablado desde la ultima vez, o al desconectar: el servidor contesta con un aviso de voz que tapa unos segundos el TG nuevo.
	// Por ODTP en BrandMeister no hace falta: alli solo hay lo que se pide en cada sesion.
	bool leaving() { if (aux >= 0 || !dmr() || (*lk) != 2 || !home || home == 4000 || gen == s_gen) return false; xSemaphoreTake(s_m, portMAX_DELAY); int c = s_cfg->cur; const Net* w = c == TMP ? &s_tmp : c >= 0 && c < NETS ? &s_cfg->n[c] : nullptr; bool y = !w || !s_keyed ? !w : !isDmr(w->kind) || strcmp(w->host, n.host) || w->port != n.port || sayTg(*w) != home; xSemaphoreGive(s_m); return y; }
	void unlink() {
		if (n.kind == ODTPK) { if (strstr(n.host, "brandmeister")) return; uint32_t f = person(); uint8_t h[12] = {0, 0, 0, 0, 4000 >> 8, 4000 & 255, uint8_t(f >> 16), uint8_t(f >> 8), uint8_t(f)}; rw(0x0911, h, 12); vTaskDelay(pdMS_TO_TICKS(60)); rw(0x0912, nullptr, 0); }
		else { txH.begin(person(), 4000, false); for (int i = 0; i < 2; i++) hbp(DT_VOICE_LC_HEADER, nullptr); for (int i = 0; i < 6; i++) { vTaskDelay(pdMS_TO_TICKS(60)); hbp(0, DMR_SILENCE_DATA + 2); } vTaskDelay(pdMS_TO_TICKS(60)); hbp(DT_TERMINATOR_WITH_LC, nullptr); }
		s_keyed = false; vTaskDelay(pdMS_TO_TICKS(60)); printf("### escucha: TG %u suelto (4000)\n", (unsigned)home);
	}
	void run() {
		const void* me = this; (*lk) = 1; if (!open()) { if (aux < 0) s_runGen = gen; printf("### escucha: no encuentro %s\n", n.host); for (int i = 0; i < 100 && alive(); i++) vTaskDelay(100); return; }
		t0 = ms(); home = sayTg(n); if (n.kind == P25K) { std::string c; listenOwner(c, uid); } else if (n.kind == NXDNK) uid = s_nxid; if (aux < 0) { s_via = n.kind; s_tg = dmr() ? home : isNum(n.kind) ? uid : 1; s_txLen = n.kind == M17K ? 16 : n.kind == YSFK ? 120 : n.kind == NXDNK ? 28 : n.kind == DSTARK ? 27 : 33; xQueueReset(s_txq); s_runGen = gen; } if (n.kind == DSTARK) dsAuth(); rOpen(); hello();
		while (alive() && netUp()) {
			if (rs >= 0) { fd_set q; FD_ZERO(&q); FD_SET(fd, &q); FD_SET(rs, &q); timeval w = {0, 20000}; select((fd > rs ? fd : rs) + 1, &q, nullptr, nullptr, &w); rfPump(); }
			uint8_t b[512]; int l = recv(fd, b, sizeof b, rs >= 0 ? MSG_DONTWAIT : 0); int64_t t = ms();
			if (l >= 4) { lastRx = t; if (n.kind == M17K) rxM17(b, l); else if (n.kind == YSFK) rxYSF(b, l); else if (n.kind == P25K) rxP25(b, l); else if (n.kind == NXDNK) rxNXDN(b, l); else if (n.kind == DSTARK) rxDS(b, l); else if (n.kind == ODTPK) { heard = true; rxODTP(b, l); } else rxDMR(b, l); }
			if (on && aux < 0 && ta.empty() && nv != namesVersion()) event();
			if (on && t - lastVoice > 1500) { if (rf) rfEnd(); else stop(); }
			if (aux < 0 && s_kick.exchange(false)) kick(); txPump();
			if (n.kind == M17K) { if ((*lk) != 2 && t - lastTx > ((*lk) == 3 ? 30000 : 5000)) hello(); if ((*lk) == 2 && t - lastRx > 30000) break; }
			else if (n.kind == DSTARK) { if (t - lastPoll > ((*lk) == 3 ? 30000 : dplus() && (*lk) == 2 ? 1000 : 4000)) hello(); if (t - lastRx > ((*lk) == 3 ? 60000 : 30000)) break; }
			else if (n.kind == YSFK || isNum(n.kind)) { if (t - lastPoll > 5000) hello(); if (t - lastRx > 60000) break; }
			else if (n.kind == ODTPK) {
				if (!heard && *good != gen && t - t0 > 6000) { *fall = gen; printf("### escucha: %s sin ODTP, conexion normal\n", n.name); break; }
				if (asked && !in && t - lastRx > 5000) (*lk) = 3;                     // BM calla si no le gusta el ID o la clave
				if (t - (in ? lastPoll : lastTx) > (in ? 5000 : fails ? 300000 : 1500)) hello(); if (t - lastRx > (in ? 15000 : (*lk) == 3 && !fails ? 60000 : 330000) || (!heard && t - t0 > 8000)) break;
			}
			else { if (step >= 5 && t - lastPoll > 5000) { lastPoll = t; uint8_t p[11]; memcpy(p, "RPTPING", 7); id4(p + 7); tx(p, 11); }
				if (step < 5 && t - lastTx > (fails ? (fails > 3 ? 300000 : 30000) : 10000)) hello(); if (step >= 5 && t - lastRx > 60000) break; }
		}
		txEnd(); rfEnd(); if (leaving()) unlink(); if (aux < 0) { if (gen != s_gen) xQueueReset(s_q); s_txOn = s_busy = false; s_tg = 0; } stop(); bye(); rClose(); s_airWho[sl].compare_exchange_strong(me, nullptr); me = this; s_airWho[2].compare_exchange_strong(me, nullptr);
	}
};
// ---- que redes DMR lleva cada tarea del walkie. Una por servidor, y no la que ya tiene abierta la web: no admiten dos veces el mismo ID.
static Net* webNet() { int c = s_cfg->cur; return c == TMP ? &s_tmp : c >= 0 && c < NETS ? &s_cfg->n[c] : nullptr; }
static bool sameSrv(const Net& a, const Net& b) { return a.port == b.port && !strcmp(a.host, b.host); }
// ODTP va siempre por el 54006: con otro puerto en la red, ahi podria responder otro servidor de la misma maquina.
static void noOdtp(Net& n, bool fell) { if (n.kind == ODTPK && (fell || n.port != 62031)) n.kind = DMRK; }
// Si dos piden el mismo prefijo en el mismo slot (al pasar de duplex a simplex), vale la primera.
static bool usable(int i) { if (!s_pre[i] || !isDmr(s_cfg->n[i].kind)) return false; for (int q = 0; q < i; q++) if (s_pre[q] == s_pre[i] && isDmr(s_cfg->n[q].kind) && slotOf(q) == slotOf(i)) return false; return true; }
static bool autoOn(int i) { return s_auto[i] ? s_auto[i] == 1 : isDmr(s_cfg->n[i].kind); }
// Los demas modos: uno de cada y dos de P25. La que elige la web cuenta como una de ellas.
static int maxOf(int kind) { return kind == P25K ? 2 : 1; }
static bool fixedNet(int i, const Net* w) {
	const Net& n = s_cfg->n[i]; if (!n.kind || isDmr(n.kind) || !autoOn(i)) return false; int left = maxOf(n.kind); const bool web = w && w->kind == n.kind; if (web) { if (sameSrv(*w, n)) return false; left--; }
	for (int q = 0; q < i; q++) { const Net& o = s_cfg->n[q]; if (o.kind != n.kind || !autoOn(q) || (web && sameSrv(*w, o))) continue; if (sameSrv(o, n)) return false; left--; }
	return left > 0;
}
static int auxNet(int k) {      // con s_m cogido
	if (!modemOn()) return -1; Net* w = webNet();
	for (int i = 0; i < NETS; i++) { if (!usable(i) || !autoOn(i) || (w && isDmr(w->kind) && sameSrv(*w, s_cfg->n[i]))) continue; bool dup = false; for (int q = 0; q < i; q++) dup |= usable(q) && autoOn(q) && sameSrv(s_cfg->n[q], s_cfg->n[i]); if (!dup && k-- == 0) return i; }
	for (int i = 0; i < NETS; i++) if (fixedNet(i, w) && k-- == 0) return i;
	return -1;
}
static Net s_auxN[AUX]; static int s_auxI[AUX]; static uint8_t s_auxP[AUX], s_auxS[AUX]; static std::atomic<bool> s_auxOn[AUX];
static bool auxSame(int k, const Net&) { xSemaphoreTake(s_m, portMAX_DELAY); int i = auxNet(k); bool ok = i >= 0 && i == s_auxI[k] && s_pre[i] == s_auxP[k] && slotOf(i) == s_auxS[k] && !memcmp(&s_cfg->n[i], &s_auxN[k], sizeof(Net)); xSemaphoreGive(s_m); return ok; }
static void auxTask(void* a) {
	int k = int(intptr_t(a)); uint32_t good = 0, fall = 0; vTaskDelay(pdMS_TO_TICKS(1000 + 300 * k));
	for (;;) { vTaskDelay(pdMS_TO_TICKS(700)); if (!netUp()) continue; Session* s = nullptr; int i;
		xSemaphoreTake(s_m, portMAX_DELAY); i = auxNet(k); if (i >= 0) { bool busy = false; for (int q = 0; q < AUX; q++) busy |= q != k && s_auxOn[q] && sameSrv(s_auxN[q], s_cfg->n[i]); if (busy) i = -1; }
		if (i >= 0) { if (i != s_auxI[k] || memcmp(&s_auxN[k], &s_cfg->n[i], sizeof(Net))) good = fall = 0; s_auxI[k] = i; s_auxN[k] = s_cfg->n[i]; s_auxP[k] = s_pre[i]; s_auxS[k] = slotOf(i); s_auxOn[k] = true; } xSemaphoreGive(s_m); if (i < 0) continue;
		s = new Session; s->n = s_auxN[k]; s->pre = s_auxP[k]; s->sl = s_auxS[k] - 1; s->aux = k; s->gen = 1; s->good = &good; s->fall = &fall; s->lk = &s_rl[i]; noOdtp(s->n, fall == 1); s->run(); delete s; s_rl[i] = 0; s_auxOn[k] = false; }
}
static void listenTask(void*) {
	for (;;) { vTaskDelay(pdMS_TO_TICKS(500)); if (!netUp()) { s_link = 0; continue; }
		Session* s = new Session; xSemaphoreTake(s_m, portMAX_DELAY); int c = s_cfg->cur; Net* w = c == TMP ? &s_tmp : c >= 0 && c < NETS ? &s_cfg->n[c] : nullptr; bool go = w && w->kind; if (go) s->n = *w; s_kick = false; noOdtp(s->n, s_fall == s_gen); s->gen = s_gen;
		if (go && s->dmr() && modemOn()) { bool def[2] = {}; for (int i = 0; i < NETS; i++) if (usable(i)) { def[slotOf(i) - 1] |= s_pre[i] == DEFR && autoOn(i); if (!s->pre && sameSrv(s_cfg->n[i], *w)) { s->pre = s_pre[i]; s->sl = slotOf(i) - 1; } } if (!def[s->sl]) { s->all = true; if (!s->pre) s->pre = DEFR; } }
		xSemaphoreGive(s_m); for (int t = 0; go && t < 30; t++) { bool busy = false; for (int q = 0; q < AUX; q++) busy |= s_auxOn[q] && (s->dmr() || s->n.kind == P25K ? sameSrv(s_auxN[q], s->n) : s_auxN[q].kind == s->n.kind); if (!busy) break; vTaskDelay(100); }
		if (go) s->run(); else { s_link = 0; s_runGen = s->gen; } delete s; }
}
// ---------------------------------------------------------------- web
static bool same(const char* a, const char* b) { size_t n = strlen(b); if (strlen(a) != n) return false; int d = 0; for (size_t i = 0; i < n; i++) d |= a[i] ^ b[i]; return d == 0; }
// ESP-IDF 5.5 no llama al manejador en el saludo: la clave se mira antes y el alta se hace despues.
static esp_err_t wsPre(httpd_req_t* r) { char q[64] = "", t[40] = ""; httpd_req_get_url_query_str(r, q, sizeof q); httpd_query_key_value(q, "t", t, sizeof t); if (same(t, s_token)) return ESP_OK; httpd_resp_send_err(r, HTTPD_401_UNAUTHORIZED, "Sin clave"); return ESP_FAIL; }
static esp_err_t wsPost(httpd_req_t* r) {
	Cli me; me.fd = httpd_req_to_sockfd(r); me.h = r->handle; int k = -1; xSemaphoreTake(s_fm, portMAX_DELAY);
	for (int i = 0; i < 3; i++) { if (s_fd[i].fd == me.fd) s_fd[i] = Cli(); if (!s_fd[i].live()) k = i; }
	if (k >= 0) s_fd[k] = me; xSemaphoreGive(s_fm); return k >= 0 ? ESP_OK : ESP_FAIL;
}
static esp_err_t ws(httpd_req_t* r) { uint8_t b[160]; httpd_ws_frame_t f = {}; f.payload = b; esp_err_t e = httpd_ws_recv_frame(r, &f, sizeof b);
	if (e == ESP_OK && f.type == HTTPD_WS_TYPE_BINARY && f.len == 35 && b[0] == 0xE3) return httpd_ws_send_frame(r, &f);      // prueba del microfono: vuelve tal cual, no sale a ninguna red
	if (e == ESP_OK && f.type == HTTPD_WS_TYPE_BINARY && f.len >= 2 && b[0] == 0xE4) {
		int me = httpd_req_to_sockfd(r); const char* no = nullptr; TxMsg q = {}; q.op = b[1];
		if (q.op == 1) { if (s_txOn && s_txFd != me) no = "Ya habla otro navegador"; else if (s_busy) no = "Canal ocupado"; else if (!s_tg) no = s_via == NXDNK ? "Falta tu NXDN ID: escríbelo en Cambiar" : s_via == P25K ? "Falta tu DMR ID: añade una red DMR en Ajustes" : "Elige antes un TG de DMR"; else if (linkNow() != 2) no = "La red no esta conectada";
			if (!no) s_txFd = me; else s_txFd.compare_exchange_strong(me, -1);
			char t[80]; httpd_ws_frame_t a = {}; a.final = true; a.type = HTTPD_WS_TYPE_TEXT; a.payload = (uint8_t*)t; a.len = snprintf(t, sizeof t, "{\"tx\":\"%s\"}", no ? no : "ok"); if (!no) xQueueSend(s_txq, &q, 0); return httpd_ws_send_frame(r, &a); }
		if (s_txFd != me) return ESP_OK; if ((q.op == 2 || (q.op == 4 && s_txLen == 120)) && f.len == s_txLen + 2) { memcpy(q.d, b + 2, s_txLen); xQueueSend(s_txq, &q, 0); } else if (q.op == 3) { xQueueSend(s_txq, &q, pdMS_TO_TICKS(100)); s_txFd = -1; }
	}
	return e; }
static void jstr(const cJSON* j, const char* k, char* d, size_t n) { const char* s = cJSON_GetStringValue(cJSON_GetObjectItem(j, k)); if (s) strlcpy(d, s, n); }
static uint32_t jnum(const cJSON* j, const char* k, uint32_t def) { const cJSON* v = cJSON_GetObjectItem(j, k); return cJSON_IsNumber(v) && v->valuedouble >= 0 && v->valuedouble <= 4294967295.0 ? uint32_t(v->valuedouble) : def; }
static esp_err_t netsGet(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK; cJSON* j = cJSON_CreateObject(); xSemaphoreTake(s_m, portMAX_DELAY); cJSON_AddNumberToObject(j, "cur", s_cfg->cur); cJSON_AddNumberToObject(j, "link", linkNow()); cJSON_AddNumberToObject(j, "via", s_via); { char v[12]; esp_app_get_elf_sha256(v, 9); cJSON_AddStringToObject(j, "ver", v); } cJSON_AddStringToObject(j, "token", s_token); cJSON_AddStringToObject(j, "call", netCall().c_str()); cJSON_AddNumberToObject(j, "max", NETS); cJSON_AddBoolToObject(j, "dup", modemDuplex()); cJSON_AddBoolToObject(j, "md", modemOn()); cJSON_AddNumberToObject(j, "nxdn", s_nxid); cJSON_AddNumberToObject(j, "busca", buscaRev()); cJSON* a = cJSON_AddArrayToObject(j, "nets");
	for (int q = 0; q <= NETS; q++) { int i = q < NETS ? q : TMP; Net& n = q < NETS ? s_cfg->n[q] : s_tmp; if (!n.kind || (i == TMP && s_cfg->cur != TMP)) continue; cJSON* o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "i", i); cJSON_AddNumberToObject(o, "kind", n.kind); cJSON_AddStringToObject(o, "name", n.name); cJSON_AddStringToObject(o, "host", n.host); cJSON_AddNumberToObject(o, "port", n.port); cJSON_AddStringToObject(o, "call", n.call); cJSON_AddNumberToObject(o, "id", n.id); cJSON_AddNumberToObject(o, "tg", n.tg); cJSON_AddNumberToObject(o, "say", sayTg(n)); if (q < NETS) { cJSON_AddNumberToObject(o, "pre", s_pre[q]); cJSON_AddNumberToObject(o, "slot", s_slot[q]); cJSON_AddNumberToObject(o, "rl", s_rl[q]); cJSON_AddBoolToObject(o, "auto", autoOn(q)); } cJSON_AddStringToObject(o, "opt", n.opt); char m[2] = {n.module, 0}; cJSON_AddStringToObject(o, "module", m); cJSON_AddBoolToObject(o, "pass", n.pass[0]); cJSON_AddItemToArray(a, o); }
	xSemaphoreGive(s_m); char* s = cJSON_PrintUnformatted(j); cJSON_Delete(j); httpd_resp_set_type(r, "application/json"); httpd_resp_set_hdr(r, "Cache-Control", "no-store"); esp_err_t e = httpd_resp_sendstr(r, s ? s : "{}"); cJSON_free(s); return e;
}
static bool netFrom(const cJSON* j, uint32_t i) {
		Net x = s_cfg->n[i]; x.kind = jnum(j, "kind", x.kind); jstr(j, "name", x.name, sizeof x.name); jstr(j, "host", x.host, sizeof x.host); jstr(j, "call", x.call, sizeof x.call); jstr(j, "pass", x.pass, sizeof x.pass); jstr(j, "opt", x.opt, sizeof x.opt); if (strcmp(x.opt, s_cfg->n[i].opt)) x.tg = 0; x.port = jnum(j, "port", x.port); x.id = jnum(j, "id", x.id); const char* m = cJSON_GetStringValue(cJSON_GetObjectItem(j, "module")); if (m && *m) x.module = *m;
		if (x.kind == ODTPK && !x.tg) x.kind = DMRK;
		if (!isDmr(x.kind)) x.id = 0; if (isNum(x.kind)) x.tg = jnum(j, "tg", x.tg); if (x.kind > DSTARK || (isNum(x.kind) && (!x.tg || x.tg > (x.kind == NXDNK ? 65535u : 16777215u))) || (x.kind && (!x.host[0] || !x.port || !x.call[0] || (isDmr(x.kind) && !x.id) || ((x.kind == M17K || x.kind == DSTARK) && (x.module < 'A' || x.module > 'Z'))))) return false;
		uint32_t p = isDmr(x.kind) ? jnum(j, "pre", s_pre[i]) : 0, sl = isDmr(x.kind) ? jnum(j, "slot", s_slot[i]) : 2; if (p > DEFR || sl < 1 || sl > 2) return false; bool ch = p != s_pre[i] || sl != s_slot[i]; s_slot[i] = sl; if (p) for (int q = 0; q < NETS; q++) if (q != int(i) && s_pre[q] == p && slotOf(q) == slotOf(i)) { s_pre[q] = 0; ch = true; }      // cada prefijo, en una sola red de cada slot
	const uint32_t au = jnum(j, "auto", 2); if (!x.kind) { ch |= s_auto[i] != 0; s_auto[i] = 0; } else if (cJSON_HasObjectItem(j, "auto")) { s_auto[i] = au ? 1 : 2; ch = true; if (au && !isDmr(x.kind)) { int left = maxOf(x.kind) - 1; for (int q = 0; q < NETS; q++) if (q != int(i) && s_cfg->n[q].kind == x.kind && autoOn(q)) { if (left > 0) left--; else s_auto[q] = 2; } } }
		s_pre[i] = p; if (ch && !savePre()) return false; s_cfg->n[i] = x; return true;
}
// Al estrenar el modem: ADN (o la primera que no sea BM ni TGIF) sin prefijo, BrandMeister 7 y TGIF 8. Solo si nunca se ha elegido.
void listenPrefixes() {
	nvs_handle_t h; size_t l = 0; if (nvs_open(netNs(), NVS_READONLY, &h) == ESP_OK) { bool had = nvs_get_blob(h, "pre", nullptr, &l) == ESP_OK; nvs_close(h); if (had) return; } xSemaphoreTake(s_m, portMAX_DELAY); uint8_t used = 0;
	for (int i = 0; i < NETS; i++) { const Net& n = s_cfg->n[i]; if (!isDmr(n.kind)) continue; bool b = strstr(n.host, "brandmeister"), t = strstr(n.host, "tgif"); uint8_t bit = b ? 1 : t ? 2 : 4; if (used & bit) continue; used |= bit; s_pre[i] = b ? 7 : t ? 8 : DEFR; }
	if (used && !(used & 4)) for (auto& p : s_pre) if (p) { p = DEFR; break; } if (used) savePre(); xSemaphoreGive(s_m);
}
bool listenSet(const cJSON* j, int i) { if (i < 0 || i >= NETS) return false; xSemaphoreTake(s_m, portMAX_DELAY); bool ok = netFrom(j, i) && save(); xSemaphoreGive(s_m); s_gen++; return ok; }
// {"cur":n} elige red (-1 = ninguna); {"i":n,"kind":...} guarda una; sin "pass" se conserva la que habia.
static esp_err_t netsSet(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK; char b[640]; int n = 0; if (r->content_len >= sizeof b) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Demasiado largo");
	while (n < (int)r->content_len) { int k = httpd_req_recv(r, b + n, r->content_len - n); if (k <= 0) return ESP_FAIL; n += k; } b[n] = 0;
	cJSON* j = cJSON_Parse(b); memset(b, 0, sizeof b); if (!j) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Datos no validos"); bool ok = true; xSemaphoreTake(s_m, portMAX_DELAY);
	if (cJSON_IsTrue(cJSON_GetObjectItem(j, "ptt"))) { Net* w = s_cfg->cur == TMP ? &s_tmp : s_cfg->cur >= 0 ? &s_cfg->n[s_cfg->cur] : nullptr; ok = w && s_via == DMRK && sayTg(*w) && linkNow() == 2; if (ok) s_kick = true; xSemaphoreGive(s_m); cJSON_Delete(j); return ok ? httpd_resp_sendstr(r, "ok") : httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Elige un TG y espera a que conecte"); }
	const cJSON* tn = cJSON_GetObjectItem(j, "tune");
	if (cJSON_IsObject(tn)) {      // {"from":i,"tg":n} con la cuenta de una red DMR guardada, o un reflector completo
		Net x = {}; uint32_t f = jnum(tn, "from", NETS);
		if (f < NETS) { x = s_cfg->n[f]; x.tg = jnum(tn, "tg", 0); ok = (x.kind == DMRK || x.kind == ODTPK) && x.tg > 0 && x.tg <= 16777215; x.kind = ODTPK; x.opt[0] = 0; if (!strstr(x.host, "brandmeister")) snprintf(x.opt, sizeof x.opt, "TS2=%u;", (unsigned)x.tg); }
		else { x.kind = jnum(tn, "kind", 0); jstr(tn, "host", x.host, sizeof x.host); jstr(tn, "call", x.call, sizeof x.call); x.port = jnum(tn, "port", 0); const char* m = cJSON_GetStringValue(cJSON_GetObjectItem(tn, "module")); x.module = m && *m ? *m : 'A'; jstr(tn, "opt", x.opt, sizeof x.opt); x.tg = isNum(x.kind) ? jnum(tn, "tg", 0) : 0; ok = (x.kind == M17K || x.kind == YSFK || (x.kind == DSTARK && (x.port == 30051 || x.port == 30001 || x.port == 20001)) || ((x.kind == P25K || x.kind == NXDNK) && x.tg && x.tg <= (x.kind == NXDNK ? 65535u : 16777215u))) && x.host[0] && x.port && x.call[0] && x.module >= 'A' && x.module <= 'Z'; }
		jstr(tn, "name", x.name, sizeof x.name); if (ok) { s_tmp = x; s_cfg->cur = TMP; }
	}
	if (cJSON_IsTrue(cJSON_GetObjectItem(j, "keep"))) { int k = 0; while (k < NETS && s_cfg->n[k].kind) k++; ok = s_cfg->cur == TMP && k < NETS; if (ok) { s_cfg->n[k] = s_tmp; s_cfg->cur = k; } }
	bool nx = false; if (cJSON_HasObjectItem(j, "nxdn")) { uint32_t v = jnum(j, "nxdn", 0); nvs_handle_t h; ok = v > 0 && v < 65520 && nvs_open(netNs(), NVS_READWRITE, &h) == ESP_OK; if (ok) { nx = v != s_nxid; ok = nvs_set_u32(h, "nxid", v) == ESP_OK && nvs_commit(h) == ESP_OK; nvs_close(h); if (ok) s_nxid = v; } }
	if (cJSON_HasObjectItem(j, "i")) { uint32_t i = jnum(j, "i", 99); ok = i < NETS && netFrom(j, i); }
	const cJSON* c = cJSON_GetObjectItem(j, "cur"); if (ok && cJSON_IsNumber(c)) { if (c->valueint < -1 || c->valueint >= NETS || (c->valueint >= 0 && !s_cfg->n[c->valueint].kind)) ok = false; else s_cfg->cur = c->valueint; }
	bool st = ok && save(); xSemaphoreGive(s_m); cJSON_Delete(j); if (!ok) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Datos no validos"); if (!st) return httpd_resp_send_err(r, HTTPD_500_INTERNAL_SERVER_ERROR, "Fallo interno de la placa; prueba otra vez"); s_gen++; httpd_resp_sendstr(r, "ok"); if (nx && modemOn()) { vTaskDelay(pdMS_TO_TICKS(500)); esp_restart(); } return ESP_OK;      // MMDVMHost lee el ID al arrancar
}
unsigned listenLink(std::string& name) { name.clear(); xSemaphoreTake(s_m, portMAX_DELAY); if (const Net* w = webNet(); w && w->kind) { name = w->name; std::string tg = std::to_string(sayTg(*w)); if (tg != "0" && name.find(tg) == std::string::npos) name += " TG " + tg; } xSemaphoreGive(s_m); return linkNow(); }
unsigned listenLinkVer() { return s_gen * 4 + linkNow(); }
uint32_t listenNxdn() { return s_nxid; }
bool listenSaved(const char* h, uint16_t p) { xSemaphoreTake(s_m, portMAX_DELAY); bool y = false; for (int i = 0; i < NETS; i++) y |= s_cfg->n[i].kind == YSFK && s_cfg->n[i].port == p && !strcasecmp(s_cfg->n[i].host, h); xSemaphoreGive(s_m); return y; }
bool listenYsf(std::string& h, uint16_t& p, std::string& name) { xSemaphoreTake(s_m, portMAX_DELAY); Net* w = webNet(); bool y = w && w->kind == YSFK; if (y) { h = w->host; p = w->port; name = !strncmp(w->name, "YSF ", 4) ? w->name + 4 : w->name; } xSemaphoreGive(s_m); return y; }
bool listenTuneYsf(const char* h, uint16_t p, const char* name) {
	Net x = {}; x.kind = YSFK; x.port = p; x.module = 'A'; strlcpy(x.host, h, sizeof x.host); snprintf(x.name, sizeof x.name, "YSF %s", name); std::string c = netCall(); if (c.empty()) { uint32_t id; listenOwner(c, id); } strlcpy(x.call, c.c_str(), sizeof x.call); if (!x.call[0]) return false;
	xSemaphoreTake(s_m, portMAX_DELAY); Net* w = webNet(); if (w && w->kind == YSFK && w->port == p && !strcasecmp(w->host, h)) { xSemaphoreGive(s_m); return true; } s_tmp = x; s_cfg->cur = TMP; bool ok = save(); xSemaphoreGive(s_m); s_gen++; return ok;
}
void listenLeaveYsf() { xSemaphoreTake(s_m, portMAX_DELAY); Net* w = webNet(); bool y = w && w->kind == YSFK; if (y) { s_cfg->cur = -1; save(); } xSemaphoreGive(s_m); if (y) s_gen++; }
// Listas de reflectores: la que se haya subido a la memoria de datos o, si no hay, la que trae el firmware.
extern const char lst_a[] asm("_binary_listas_gz_start"), lst_b[] asm("_binary_listas_gz_end");
uint8_t* listenList(size_t& n) {
	n = 0; FILE* f = strcmp(netNs(), "hs") ? nullptr : fopen("/data/listas.gz", "rb"); if (f) { fseek(f, 0, SEEK_END); n = ftell(f); rewind(f); } else n = lst_b - lst_a; uint8_t* b = (uint8_t*)heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
	if (f) { if (b && fread(b, 1, n, f) != n) { free(b); b = nullptr; } fclose(f); } else if (b) memcpy(b, lst_a, n); return b;
}
static esp_err_t listGet(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK; FILE* f = strcmp(netNs(), "hs") ? nullptr : fopen("/data/listas.gz", "rb"); httpd_resp_set_type(r, "text/plain; charset=utf-8"); httpd_resp_set_hdr(r, "Content-Encoding", "gzip"); if (!f) return httpd_resp_send(r, lst_a, lst_b - lst_a); httpd_resp_set_hdr(r, "Cache-Control", "max-age=3600");
	char* b = (char*)heap_caps_malloc(4096, MALLOC_CAP_SPIRAM); size_t n; esp_err_t e = b ? ESP_OK : ESP_FAIL; while (e == ESP_OK && (n = fread(b, 1, 4096, f)) > 0) e = httpd_resp_send_chunk(r, b, n); fclose(f); free(b); return e == ESP_OK ? httpd_resp_send_chunk(r, nullptr, 0) : ESP_FAIL;
}
static esp_err_t listSet(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK; size_t len = r->content_len, got = 0; if (len < 20 || len > 100000) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Tamano no valido");
	char* b = (char*)heap_caps_malloc(len, MALLOC_CAP_SPIRAM); if (!b) return httpd_resp_send_err(r, HTTPD_500_INTERNAL_SERVER_ERROR, "Fallo interno de la placa; prueba otra vez"); while (got < len) { int k = httpd_req_recv(r, b + got, len - got); if (k <= 0) { free(b); return ESP_FAIL; } got += k; }
	bool ok = b[0] == 0x1f && uint8_t(b[1]) == 0x8b; if (ok) { FILE* f = fopen("/data/listas.tmp", "wb"); ok = f && fwrite(b, 1, len, f) == len; if (f && fclose(f) != 0) ok = false; ok = ok && rename("/data/listas.tmp", "/data/listas.gz") == 0; if (ok) wiresxReload(); } free(b); return ok ? httpd_resp_sendstr(r, "ok") : httpd_resp_send_err(r, HTTPD_500_INTERNAL_SERVER_ERROR, "Fallo interno de la placa; prueba otra vez");
}
// Informe del microfono que manda la pagina: solo en RAM, el ultimo.
static std::string s_diag;
static esp_err_t diag(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK; if (r->method == HTTP_GET) { xSemaphoreTake(s_m, portMAX_DELAY); std::string s = s_diag; xSemaphoreGive(s_m); httpd_resp_set_type(r, "application/json"); return httpd_resp_send(r, s.data(), s.size()); }
	if (r->content_len > 4000) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Demasiado largo"); std::string s(r->content_len, 0); size_t n = 0; while (n < s.size()) { int k = httpd_req_recv(r, &s[n], s.size() - n); if (k <= 0) return ESP_FAIL; n += k; }
	xSemaphoreTake(s_m, portMAX_DELAY); s_diag = s; xSemaphoreGive(s_m); return httpd_resp_sendstr(r, "ok");
}
static esp_err_t recGet(httpd_req_t* r) { if (!netAuth(r)) return ESP_OK; Rec& x = s_rec[strstr(r->uri, "rx") ? 1 : 0]; httpd_resp_set_type(r, "application/octet-stream"); return httpd_resp_send(r, (const char*)x.d, x.n * 33); }
static esp_err_t page(httpd_req_t* r) { if (!netOwned()) { httpd_resp_set_status(r, "302 Found"); httpd_resp_set_hdr(r, "Location", "/asistente"); return httpd_resp_send(r, nullptr, 0); } if (!netAuth(r)) return ESP_OK; httpd_resp_set_type(r, "text/html; charset=utf-8"); httpd_resp_set_hdr(r, "Cache-Control", "no-store"); httpd_resp_set_hdr(r, "Content-Encoding", "gzip"); return httpd_resp_send(r, page_a, page_b - page_a); }
static esp_err_t gz(httpd_req_t* r, const char* t, const uint8_t* a, const uint8_t* b) { httpd_resp_set_type(r, t); httpd_resp_set_hdr(r, "Content-Encoding", "gzip"); httpd_resp_set_hdr(r, "Cache-Control", "no-store"); return httpd_resp_send(r, (const char*)a, b - a); }
static esp_err_t js(httpd_req_t* r) { return gz(r, "text/javascript", js_a, js_b); }
static esp_err_t wasm(httpd_req_t* r) { return gz(r, "application/wasm", wasm_a, wasm_b); }
void listenInit() {
	s_m = xSemaphoreCreateMutex(); s_fm = xSemaphoreCreateMutex(); s_rec = (Rec*)heap_caps_calloc(2, sizeof(Rec), MALLOC_CAP_SPIRAM); s_txq = xQueueCreate(24, sizeof(TxMsg)); s_q = xQueueCreateWithCaps(48, sizeof(Msg), MALLOC_CAP_SPIRAM); s_cfg = (Store*)heap_caps_calloc(1, sizeof(Store), MALLOC_CAP_SPIRAM);
	for (int i = 0; i < 32; i++) s_token[i] = "0123456789abcdef"[esp_random() & 15];
	bool ok = load(); nvsStats("al arrancar"); if (!ok) { memset(s_cfg, 0, sizeof *s_cfg); s_cfg->magic = MAGIC; s_cfg->cur = -1; }
	xTaskCreatePinnedToCore(sendTask, "voz", 4096, nullptr, 6, nullptr, 0); xTaskCreatePinnedToCore(listenTask, "escucha", 8192, nullptr, 5, nullptr, 0);
}
// Las tareas del walkie, con la pila en la PSRAM. Solo con modem.
void listenRadio() { if (!modemOn()) return; wiresxStart(); xTaskCreatePinnedToCoreWithCaps(hubTask, "radio", 4096, nullptr, 7, nullptr, 0, MALLOC_CAP_SPIRAM); xTaskCreatePinnedToCoreWithCaps(p25Task, "radio25", 4096, nullptr, 7, nullptr, 0, MALLOC_CAP_SPIRAM); for (int i = 0; i < AUX; i++) { s_auxI[i] = -1; char t[8]; snprintf(t, sizeof t, "red%d", i); xTaskCreatePinnedToCoreWithCaps(auxTask, t, 8192, (void*)intptr_t(i), 5, nullptr, 0, MALLOC_CAP_SPIRAM); } }
void listenStart(httpd_handle_t h) {
	httpd_uri_t w = {"/ws", HTTP_GET, ws, nullptr}; w.is_websocket = true; w.ws_pre_handshake_cb = wsPre; w.ws_post_handshake_cb = wsPost; httpd_register_uri_handler(h, &w);
	const httpd_uri_t u[] = { {"/", HTTP_GET, page, nullptr}, {"/escuchar", HTTP_GET, page, nullptr}, {"/voz.js", HTTP_GET, js, nullptr}, {"/listas.txt", HTTP_GET, listGet, nullptr}, {"/api/diag", HTTP_GET, diag, nullptr}, {"/api/diag", HTTP_POST, diag, nullptr}, {"/api/voz/tx", HTTP_GET, recGet, nullptr}, {"/api/voz/rx", HTTP_GET, recGet, nullptr}, {"/api/listas", HTTP_POST, listSet, nullptr}, {"/voz.wasm", HTTP_GET, wasm, nullptr}, {"/api/nets", HTTP_GET, netsGet, nullptr}, {"/api/nets", HTTP_POST, netsSet, nullptr} }; for (auto& x : u) httpd_register_uri_handler(h, &x);
}
// Quien es el dueno, para el panel: lo dicho en el asistente o, si falta, lo de la primera red.
void listenOwner(std::string& call, uint32_t& id) {
	call = netCall(); id = 0; if (!s_m) return; xSemaphoreTake(s_m, portMAX_DELAY); for (const Net& n : s_cfg->n) { if (!n.kind) continue; if (call.empty()) call = n.call; if (!id && isDmr(n.kind)) id = n.id > 16777215 ? n.id / 100 : n.id; } xSemaphoreGive(s_m);
}
