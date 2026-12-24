// SPDX-License-Identifier: GPL-2.0-or-later
#include "listen.h"
#include "net.h"
#include "modem.h"
#include "port.h"
#include "M17.h"
#include "DMREmbeddedData.h"
#include "DMRTA.h"
#include "DMREMB.h"
#include "DMRFullLC.h"
#include "DMRSlotType.h"
#include "DMRDefines.h"
#include "Sync.h"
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
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "mbedtls/sha256.h"
#include "esp_ota_ops.h"
#include "nvs.h"
#include <atomic>
#include <cstring>
#include <string>
extern const char page_a[] asm("_binary_escuchar_html_start"), page_b[] asm("_binary_escuchar_html_end");
extern const uint8_t js_a[] asm("_binary_voz_js_gz_start"), js_b[] asm("_binary_voz_js_gz_end"), wasm_a[] asm("_binary_voz_wasm_gz_start"), wasm_b[] asm("_binary_voz_wasm_gz_end");

enum Kind : uint8_t { M17K = 1, YSFK = 2, DMRK = 3, ODTPK = 4 };      // ODTP: terminal suscrito a un TG, sin estaticos ni PTT
struct Net { char name[24], host[64], call[10], pass[64], opt[64]; uint8_t kind; uint16_t port; uint32_t id, tg; char module; };
static const int NETS = 16, TMP = 99;                  // TMP: lo marcado en /escuchar, sin guardar
struct Store { uint32_t magic; int32_t cur; Net n[NETS]; };
static const uint32_t MAGIC = 0x4D4C5331;
static Store* s_cfg; static Net s_tmp; static std::atomic<bool> s_kick{false}; static std::atomic<int> s_via{0}; static uint32_t s_fall = 0, s_good = 0; static SemaphoreHandle_t s_m; static std::atomic<uint32_t> s_gen{1};
static std::atomic<int> s_link{0};                      // 0 parado, 1 conectando, 2 conectado, 3 rechazado
static char s_token[33]; struct Cli { int fd = -1; httpd_handle_t h = nullptr; bool operator==(const Cli& o) const { return fd == o.fd && h == o.h; } bool live() const { return fd >= 0 && httpd_ws_get_fd_info(h, fd) == HTTPD_WS_CLIENT_WEBSOCKET; } };
// Cada red va en su clave (n0..n15): NVS no reescribe lo que no cambia, y asi hay sitio y menos desgaste.
static void nvsStats(const char* t) { nvs_stats_t q; if (nvs_get_stats(nullptr, &q) == ESP_OK) printf("### ajustes: %s; usadas %u, libres %u, total %u\n", t, (unsigned)q.used_entries, (unsigned)q.available_entries, (unsigned)q.total_entries); }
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
// Tramas DMR como las quieren las redes y MMDVMHost, siempre por el slot 2.
struct Hbp {
	uint8_t k = 0, q = 0; uint32_t id = 0, from = 0, to = 0; bool pv = false; CDMREmbeddedData e;
	void begin(uint32_t a, uint32_t d, bool p) { k = q = 0; id = esp_random() | 1; from = a; to = d; pv = p; e.setLC(CDMRLC(pv ? FLCO::USER_USER : FLCO::GROUP, from, to)); }
	void make(uint8_t* p, uint8_t ty, const uint8_t* ambe, uint32_t me) {      // ty: cabecera, final o 0 = voz
		memset(p, 0, 55); memcpy(p, "DMRD", 4); p[4] = q++; p[5] = from >> 16; p[6] = from >> 8; p[7] = from; p[8] = to >> 16; p[9] = to >> 8; p[10] = to; p[11] = me >> 24; p[12] = me >> 16; p[13] = me >> 8; p[14] = me; memcpy(p + 16, &id, 4); uint8_t* d = p + 20; p[15] = pv ? 0xC0 : 0x80;
		if (ty) { CDMRLC lc(pv ? FLCO::USER_USER : FLCO::GROUP, from, to); CDMRFullLC full; full.encode(lc, d, ty); CDMRSlotType st; st.setColorCode(1); st.setDataType(ty); st.getData(d); CSync::addDMRDataSync(d, false); p[15] |= 0x20 | ty; }
		else { memcpy(d, ambe, 33); if (k == 0) { CSync::addDMRAudioSync(d, false); p[15] |= 0x10; } else { CDMREMB m; m.setColorCode(1); m.setPI(false); m.setLCSS(e.getData(d, k)); m.getData(d); p[15] |= k; } k = (k + 1) % 6; }
	}
};
struct Session {
	Net n; int fd = -1; sockaddr_in to = {}; uint32_t gen;
	int64_t lastTx = 0, lastRx = 0, lastVoice = 0; int step = 0; unsigned fails = 0;
	bool on = false; uint32_t sid = 0; std::string src, dst, ta; CDMREmbeddedData emb; CDMRTA alias{2};
	static int64_t ms() { return esp_timer_get_time() / 1000; }
	bool dmr() const { return n.kind == DMRK || n.kind == ODTPK; } uint32_t seq = 0, rtSeq = 0; bool heard = false, in = false, asked = false; int64_t t0 = 0;
	const char* mode() const { return n.kind == M17K ? "M17" : n.kind == YSFK ? "YSF" : "DMR"; }
	void tx(const void* d, size_t l) { sendto(fd, d, l, 0, (sockaddr*)&to, sizeof to); lastTx = ms(); }
	void event() { char b[200]; int l = snprintf(b, sizeof b, "{\"on\":%s,\"mode\":\"%s\",\"src\":\"%s\",\"dst\":\"%s\",\"ta\":\"%s\"}", on ? "true" : "false", mode(), src.c_str(), dst.c_str(), ta.c_str()); if (l < (int)sizeof b) push(true, b, l); }
	void start(uint32_t id, const std::string& a, const std::string& b) { stop(); on = true; rec(1, nullptr); sid = id; src = a; dst = b; ta.clear(); emb.reset(); lastVoice = ms(); act(src.c_str(), dst.c_str(), nullptr, true); event(); }
	void stop() { if (!on) return; on = false; if (out) { out = false; outF(DT_TERMINATOR_WITH_LC, nullptr); } act("", "", nullptr, false); event(); }
	void voice(const uint8_t* d, size_t l) { uint8_t b[160]; if (dmr()) rec(1, d); b[0] = dmr() ? DMRK : n.kind; memcpy(b + 1, d, l); push(false, b, l + 1); lastVoice = ms(); }
	bool open() {
		addrinfo h = {}, *r = nullptr; h.ai_family = AF_INET; h.ai_socktype = SOCK_DGRAM; if (getaddrinfo(n.host, nullptr, &h, &r) != 0 || !r) return false;
		to = *(sockaddr_in*)r->ai_addr; to.sin_port = htons(n.kind == ODTPK ? 54006 : n.port); freeaddrinfo(r); fd = socket(AF_INET, SOCK_DGRAM, 0); if (fd < 0) return false;
		if (connect(fd, (sockaddr*)&to, sizeof to) != 0) { ::close(fd); fd = -1; return false; }   // solo se aceptan datos de ese servidor
		timeval tv = {0, 20000}; setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); lastRx = ms(); return true;
	}
	void hello() {
		uint8_t b[320];
		if (n.kind == M17K) { std::string c = std::string(n.call) + "        "; c = c.substr(0, 8) + "L"; memcpy(b, "CONN", 4); M17::encodeCallsign(c, b + 4); b[10] = n.module; tx(b, 11); }
		else if (n.kind == YSFK) { snprintf((char*)b, 15, "YSFP%-10.10s", n.call); tx(b, 14); }
		else if (n.kind == ODTPK) { le4(b, strstr(n.host, "brandmeister") ? person() : n.id); b[4] = 0x21; memcpy(b + 5, "MMDVM-ESP32", 11); rw(0x0000, b, 16); }
		else { step = 1; memcpy(b, "RPTL", 4); id4(b + 4); tx(b, 8); }
	}
	void bye() {
		uint8_t b[16] = {}; if (fd < 0) return;
		if (n.kind == M17K) { std::string c = std::string(n.call) + "        "; memcpy(b, "DISC", 4); M17::encodeCallsign(c.substr(0, 8) + "L", b + 4); tx(b, 10); }
		else if (n.kind == YSFK) { snprintf((char*)b, 15, "YSFU%-10.10s", n.call); tx(b, 14); }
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
			in = false; if (asked) { s_link = 3; printf("### escucha: %s rechaza (ODTP)\n", n.name); asked = false; lastTx = ms(); fails = 4; return; }
			uint8_t t[128], h[32]; size_t k = strlen(n.pass); if (len > 64) return; memcpy(t, p, len); memcpy(t + len, n.pass, k); mbedtls_sha256(t, len + k, h, 0); asked = true; rw(0x0003, h, 32);
		} else if (ty == 0x0000) { if (in) return; in = true; asked = false; s_good = gen; up(); uint8_t s[8]; le4(s, 7); le4(s + 4, n.tg); rw(0x0901, s, 8); if (priv()) { le4(s, 5); le4(s + 4, person()); rw(0x0901, s, 8); } printf("### escucha: ODTP suscrito al TG %u\n", (unsigned)n.tg); }
		else if (ty == 0x0001) { in = false; asked = false; stop(); s_link = 1; }
		else if (ty == 0x0911 && len >= 9) { uint32_t d = p[3] << 16 | p[4] << 8 | p[5], a = p[6] << 16 | p[7] << 8 | p[8]; bool pv = (p[0] & 0x3f) == 3; if ((pv ? !(priv() && d == person()) : d != n.tg) || (on && sid == a)) return; start(a, std::to_string(a), "TG " + std::to_string(d)); alias.reset(); outBegin(a, d); }
		else if (ty == 0x0928 && len >= 12) { uint32_t a = p[4] | p[5] << 8 | p[6] << 16, d = p[8] | p[9] << 8 | p[10] << 16; if (d != n.tg && !(priv() && d == person())) return; if (!on || sid != a) { start(a, std::to_string(a), "TG " + std::to_string(d)); alias.reset(); outBegin(a, d); } if (len >= 22 && ta.empty()) { ta = clean((char*)p + 12, 10); if (!ta.empty()) { act("", "", ta.c_str(), true); event(); } } }
		else if (ty == 0x0920 && len >= 27) { if (!on) start(0, "?", "TG " + std::to_string(n.tg)); uint8_t v[33] = {}; memcpy(v, p, 13); v[13] = p[13] & 0xF0; v[19] = p[13] & 0x0F; memcpy(v + 20, p + 14, 13); if (out) outF(0, v); voice(v, 33); }
		else if (ty == 0x0927 && len >= 9 && on) addTA(p);
		else if (ty == 0x0912) stop();
	}
	void up() { if (s_link != 2) { printf("### escucha: conectado a %s\n", n.name); s_link = 2; } fails = 0; }
	void rxM17(uint8_t* b, int l) {
		if (l == 4 && !memcmp(b, "ACKN", 4)) up(); else if (l == 4 && !memcmp(b, "NACK", 4)) s_link = 3;
		else if (l == 10 && !memcmp(b, "PING", 4)) { std::string c = std::string(n.call) + "        "; memcpy(b, "PONG", 4); M17::encodeCallsign(c.substr(0, 8) + "L", b + 4); tx(b, 10); up(); }
		else if (l == 54 && !memcmp(b, "M17 ", 4)) { if (talking || rf) return; M17::Stream s; if (!M17::parse(b, l, s)) return; if (!on && !s.last) start(s.sid, clean(s.src.c_str(), 12), clean(s.dst.c_str(), 12)); if (!on || s.sid != sid) return; toRf(b, 54); uint8_t v[18]; memcpy(v, b + 18, 2); memcpy(v + 2, b + 36, 16); voice(v, 18); if (s.last) stop(); }
	}
	void rxYSF(uint8_t* b, int l) {
		if (!memcmp(b, "YSFP", 4)) up();
		else if (l == 155 && !memcmp(b, "YSFD", 4) && !talking && !rf) { std::string a = clean((char*)b + 14, 10); bool eot = b[34] & 1; if (!on && !eot) start(0, a, clean((char*)b + 24, 10)); if (!on || a != src) return; toRf(b, 155); voice(b + 35, 120); if (eot) stop(); }
	}
	void rxDMR(uint8_t* b, int l) {
		uint8_t o[320];
		if (l >= 6 && !memcmp(b, "MSTNAK", 6)) { printf("### escucha: %s rechaza (paso %d)\n", n.name, step); if (step >= 2) s_link = 3; step = 0; fails++; lastTx = ms(); stop(); }
		else if (l >= 5 && !memcmp(b, "MSTCL", 5)) { step = 0; stop(); lastTx = ms(); }
		else if (l >= 10 && !memcmp(b, "RPTACK", 6)) {
			if (step == 1) { uint8_t t[4 + 64]; size_t p = strlen(n.pass); memcpy(t, b + 6, 4); memcpy(t + 4, n.pass, p); memcpy(o, "RPTK", 4); id4(o + 4); mbedtls_sha256(t, 4 + p, o + 8, 0); step = 2; tx(o, 40); }
			else if (step == 2) { char c[310]; memset(c, 0, sizeof c); memcpy(c, "RPTC", 4); id4((uint8_t*)c + 4); snprintf(c + 8, sizeof c - 8, "%-8.8s%09u%09u%02u%02u%8.8s%9.9s%03d%-20.20s%-19.19s%c%-124.124s%-40.40s%-40.40s", n.call, 433000000u, 433000000u, 1u, 1u, "0.000000", "00.000000", 0, "", "Escucha", '4', "", "20250828", "MMDVM_MMDVM_HS_Hat"); step = 3; tx(c, 302); }
			else if (step == 3) { if (n.opt[0]) { memcpy(o, "RPTO", 4); id4(o + 4); size_t p = strlen(n.opt); memcpy(o + 8, n.opt, p); step = 4; tx(o, 8 + p); } else { step = 5; up(); } }
			else if (step == 4) { step = 5; up(); }
		}
		else if (l >= 53 && !memcmp(b, "DMRD", 4) && step >= 4 && !talking && !rf) {
			uint8_t f = b[15]; { uint32_t d = b[8] << 16 | b[9] << 8 | b[10]; if (n.tg && ((f & 0x40) ? !rfSrc || d != rfSrc : d != n.tg)) return; } uint32_t a = b[5] << 16 | b[6] << 8 | b[7], d = b[8] << 16 | b[9] << 8 | b[10], id = b[16] << 24 | b[17] << 16 | b[18] << 8 | b[19]; const uint8_t* v = b + 20; b[15] |= 0x80; if (!on || id == sid) toRf(b, l);
			if (f & 0x20) { if ((f & 15) == 2 && on && id == sid) stop(); return; }
			if (!on) start(id, std::to_string(a), ((f & 0x40) ? "" : "TG ") + std::to_string(d)); if (id != sid) return;
			voice(v, 33);
			if (!(f & 0x10)) { CDMREMB e; e.putData(v); if (emb.addData(v, e.getLCSS()) && emb.isValid()) { uint8_t r[9]; if (emb.getRawData(r)) addTA(r); emb.reset(); } }
		}
	}
	// ---- radio: con un modem configurado hace de pasarela de MMDVMHost por los puertos internos
	int rs = -1; sockaddr_in rto = {}; bool rf = false, out = false; uint32_t home = 0, rfSrc = 0; Hbp ho;
	void rOpen() {
		home = n.tg; if (!modemOn()) return; int lp = dmr() ? 62031 : n.kind == YSFK ? 4200 : 17010, rp = dmr() ? 62032 : n.kind == YSFK ? 3200 : 17011; sockaddr_in a = {}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); rto = a; a.sin_port = htons(lp); rto.sin_port = htons(rp);
		rs = socket(AF_INET, SOCK_DGRAM, 0); if (rs >= 0 && bind(rs, (sockaddr*)&a, sizeof a) != 0) { ::close(rs); rs = -1; } if (rs < 0) printf("### modem: no puedo unir la red\n");
	}
	void toRf(const uint8_t* d, size_t l) { if (rs >= 0) sendto(rs, d, l, 0, (sockaddr*)&rto, sizeof rto); }
	void outF(uint8_t ty, const uint8_t* v) { uint8_t p[55]; ho.make(p, ty, v, n.id); toRf(p, sizeof p); }
	void outBegin(uint32_t a, uint32_t d) { if (rs < 0) return; ho.begin(a, d, d == person()); out = true; for (int i = 0; i < 2; i++) outF(DT_VOICE_LC_HEADER, nullptr); }
	void act(const char* a, const char* b, const char* t, bool o) { if (rs < 0) netActivity(mode(), dmr() ? 2 : 0, a, b, t, o); }      // con modem ya lo apunta MMDVMHost
	// Cambiar de TG: lo pide la radio al pulsar en otro, y vuelve al elegido al hablar desde el navegador.
	void tune(uint32_t d) { if (d == n.tg) return; if (n.kind == ODTPK) { uint8_t s[8]; le4(s, 7); le4(s + 4, n.tg); rw(0x0902, s, 8); le4(s + 4, d); rw(0x0901, s, 8); } printf("### radio: TG %u\n", (unsigned)d); n.tg = d; }
	void rfEnd() { if (!rf) return; if (n.kind == ODTPK) for (int i = 0; i < 3; i++) { if (i) vTaskDelay(pdMS_TO_TICKS(20)); rw(0x0912, nullptr, 0); } stop(); rf = false; }
	void rfDMR(uint8_t* b) {
		uint8_t f = b[15], ty = f & 15; bool pv = f & 0x40, dat = f & 0x20; uint32_t a = b[5] << 16 | b[6] << 8 | b[7], d = b[8] << 16 | b[9] << 8 | b[10], id = b[16] << 24 | b[17] << 16 | b[18] << 8 | b[19]; bool raw = n.kind == DMRK, eot = dat && ty == DT_TERMINATOR_WITH_LC, head = dat && ty == DT_VOICE_LC_HEADER;
		if (!raw && ((pv && !(d == 9990 && strstr(n.host, "brandmeister"))) || (!pv && d == 4000))) return; rfSrc = a;
		if ((head || !dat) && (!on || id != sid)) {
			if (n.tg && d != 4000 && (!pv || !raw)) tune(d); start(id, std::to_string(a), (pv ? "" : "TG ") + std::to_string(d)); rf = true;
			if (!raw) { uint8_t h[12] = {uint8_t(pv ? 3 : 0), 0, 0, b[8], b[9], b[10], b[5], b[6], b[7]}; rw(0x0911, h, 12); }
		}
		if (raw) { id4(b + 11); b[15] |= 0x80; tx(b, 55); } else if (!dat) { uint8_t v[27]; pack(v, b + 20); rw(0x0920, v, 27); }
		if (!dat && on) voice(b + 20, 33); if (eot) rfEnd();
	}
	void rfPump() {
		uint8_t b[200]; int l; while (rs >= 0 && (l = recv(rs, b, sizeof b, MSG_DONTWAIT)) > 0) {
			if (s_link != 2 || talking || (on && !rf)) continue;
			if (dmr()) { if (l == 55 && !memcmp(b, "DMRD", 4)) rfDMR(b); }
			else if (n.kind == YSFK) { if (l != 155 || memcmp(b, "YSFD", 4)) continue; bool e = b[34] & 1; if (!on && e) continue; if (!on) { start(0, clean((char*)b + 14, 10), clean((char*)b + 24, 10)); rf = true; } char c[11]; snprintf(c, sizeof c, "%-10.10s", n.call); memcpy(b + 4, c, 10); tx(b, 155); voice(b + 35, 120); if (e) rfEnd(); }
			else { if (l != 54 || memcmp(b, "M17 ", 4)) continue; uint16_t c = M17::crc(b, 52); b[52] = c >> 8; b[53] = c; M17::Stream s; if (!M17::parse(b, l, s) || (!on && s.last)) continue; if (!on || s.sid != sid) { start(s.sid, clean(s.src.c_str(), 12), clean(s.dst.c_str(), 12)); rf = true; } tx(b, 54); uint8_t v[18]; memcpy(v, b + 18, 2); memcpy(v + 2, b + 36, 16); voice(v, 18); if (s.last) rfEnd(); }
		}
	}
	static void pack(uint8_t* a, const uint8_t* v) { memcpy(a, v, 13); a[13] = (v[13] & 0xF0) | (v[19] & 0x0F); memcpy(a + 14, v + 20, 13); }
	uint32_t person() const { return n.id > 16777215 ? n.id / 100 : n.id; }      // el DMR ID sin el sufijo
	// ---- transmitir: solo con lo que llega de un navegador que mantiene pulsado el PTT
	bool talking = false; uint8_t txK = 0; uint32_t txId = 0; int64_t txT0 = 0, txLast = 0; Hbp txH;
	bool priv() const { return n.tg == 9990 && strstr(n.host, "brandmeister"); }                // en BM el eco es llamada privada
	void hbp(uint8_t ty, const uint8_t* ambe) { uint8_t p[55]; txH.make(p, ty, ambe, n.id); tx(p, sizeof p); }
	uint16_t txFn = 0; bool hasEnd = false; uint8_t endF[120];
	void m17(const uint8_t* v, bool last) { uint8_t b[M17::PACKET_LENGTH]; M17::build(b, uint16_t(txId), n.call, "@ALL", txFn, last, v); txFn = (txFn + 1) & 0x7FFF; tx(b, sizeof b); }
	void ysf(const uint8_t* v, bool last) { uint8_t b[155] = {}; snprintf((char*)b, 35, "YSFD%-10.10s%-10.10s%-10.10s", n.call, n.call, "ALL"); b[34] = (txK++ & 0x7F) << 1 | last; memcpy(b + 35, v, 120); tx(b, 155); }
	void txBegin() {
		if (talking || on || s_link != 2 || (dmr() && !n.tg)) return; if (dmr() && home) tune(home); if (!dmr()) { talking = true; txK = 0; txFn = 0; txId = esp_random(); txT0 = txLast = ms(); hasEnd = false; netActivity(mode(), 0, n.call, n.kind == M17K ? "@ALL" : "ALL", nullptr, true); printf("### PTT: %s\n", n.name); return; }
		talking = true; rec(0, nullptr); txT0 = txLast = ms(); uint32_t f = person(); txH.begin(f, n.tg, priv());
		if (n.kind == ODTPK) { uint8_t h[12] = {uint8_t(priv() ? 3 : 0), 0, 0, uint8_t(n.tg >> 16), uint8_t(n.tg >> 8), uint8_t(n.tg), uint8_t(f >> 16), uint8_t(f >> 8), uint8_t(f)}; rw(0x0911, h, 12); } else for (int i = 0; i < 2; i++) hbp(DT_VOICE_LC_HEADER, nullptr);
		netActivity(mode(), 2, std::to_string(f).c_str(), ("TG " + std::to_string(n.tg)).c_str(), nullptr, true); printf("### PTT: TG %u\n", (unsigned)n.tg);
	}
	void txVoice(const uint8_t* v) {
		if (!talking) return; txLast = ms(); if (n.kind == M17K) return m17(v, false); if (n.kind == YSFK) return ysf(v, false); rec(0, v); if (n.kind != ODTPK) return hbp(0, v);
		uint8_t a[27]; pack(a, v); rw(0x0920, a, 27);
	}
	void txEnd() {
		if (!talking) return; talking = false; if (n.kind == M17K) { static const uint8_t q[16] = {1, 0, 9, 0x43, 0x9c, 0xe4, 0x21, 8, 1, 0, 9, 0x43, 0x9c, 0xe4, 0x21, 8}; m17(q, true); } else if (n.kind == YSFK) { if (hasEnd) ysf(endF, true); } else if (n.kind == ODTPK) for (int i = 0; i < 3; i++) { if (i) vTaskDelay(pdMS_TO_TICKS(20)); rw(0x0912, nullptr, 0); } else hbp(DT_TERMINATOR_WITH_LC, nullptr);
		netActivity(mode(), dmr() ? 2 : 0, "", "", nullptr, false); printf("### PTT: fin, %d ms\n", (int)(ms() - txT0));
	}
	void txPump() {
		TxMsg q; while (xQueueReceive(s_txq, &q, 0) == pdTRUE) { if (q.op == 1) txBegin(); else if (q.op == 2) txVoice(q.d); else if (q.op == 4) { memcpy(endF, q.d, 120); hasEnd = true; } else txEnd(); }
		if (talking && ms() - txLast > 1500) txEnd();                       // el navegador se ha ido
		if (talking && ms() - txT0 > 180000) { txEnd(); push(true, "{\"tx\":\"Cortado: 3 minutos seguidos\"}", 37); }
		s_busy = on; s_txOn = talking;
	}
	// PTT breve y en silencio con el ID del usuario, para que la red enlace el TG. Solo cuando lo pulsa el.
	void kick() {
		if (n.kind != DMRK || step < 5 || !n.tg || on || talking) return; txBegin(); int64_t t = ms();
		for (int i = 0; i < 6; i++) { hbp(0, DMR_SILENCE_DATA + 2); t += 60; int64_t w = t - ms(); if (w > 0) vTaskDelay(pdMS_TO_TICKS(w)); } txEnd();
	}
	void run() {
		s_link = 1; if (!open()) { printf("### escucha: no encuentro %s\n", n.host); for (int i = 0; i < 100 && gen == s_gen; i++) vTaskDelay(100); return; }
		t0 = ms(); s_via = n.kind; s_tg = dmr() ? n.tg : 1; s_txLen = n.kind == M17K ? 16 : n.kind == YSFK ? 120 : 33; xQueueReset(s_txq); rOpen(); hello();
		while (gen == s_gen && netUp()) {
			if (rs >= 0) { fd_set q; FD_ZERO(&q); FD_SET(fd, &q); FD_SET(rs, &q); timeval w = {0, 20000}; select((fd > rs ? fd : rs) + 1, &q, nullptr, nullptr, &w); rfPump(); }
			uint8_t b[512]; int l = recv(fd, b, sizeof b, rs >= 0 ? MSG_DONTWAIT : 0); int64_t t = ms();
			if (l >= 4) { lastRx = t; if (n.kind == M17K) rxM17(b, l); else if (n.kind == YSFK) rxYSF(b, l); else if (n.kind == ODTPK) { heard = true; rxODTP(b, l); } else rxDMR(b, l); }
			if (on && t - lastVoice > 1500) { if (rf) rfEnd(); else stop(); }
			if (s_kick.exchange(false)) kick(); txPump();
			if (n.kind == M17K) { if (s_link != 2 && t - lastTx > (s_link == 3 ? 30000 : 5000)) hello(); if (s_link == 2 && t - lastRx > 30000) break; }
			else if (n.kind == YSFK) { if (t - lastTx > 5000) hello(); if (t - lastRx > 60000) break; }
			else if (n.kind == ODTPK) {
				if (!heard && s_good != gen && t - t0 > 6000) { s_fall = gen; printf("### escucha: %s sin ODTP, conexion normal\n", n.name); break; }
				if (asked && !in && t - lastRx > 5000) s_link = 3;                     // BM calla si no le gusta el ID o la clave
				if (t - lastTx > (in ? 5000 : fails ? 300000 : 1500)) hello(); if (t - lastRx > (in ? 15000 : s_link == 3 && !fails ? 60000 : 330000) || (!heard && t - t0 > 8000)) break;
			}
			else { if (step >= 5 && t - lastTx > 5000) { uint8_t p[11]; memcpy(p, "RPTPING", 7); id4(p + 7); tx(p, 11); }
				if (step < 5 && t - lastTx > (fails ? (fails > 3 ? 300000 : 30000) : 10000)) hello(); if (step >= 5 && t - lastRx > 60000) break; }
		}
		txEnd(); rfEnd(); if (gen != s_gen) xQueueReset(s_q); s_txOn = s_busy = false; s_tg = 0; stop(); bye(); if (rs >= 0) ::close(rs);
	}
};
static void listenTask(void*) {
	for (;;) { vTaskDelay(pdMS_TO_TICKS(500)); if (!netUp()) { s_link = 0; continue; }
		Session* s = new Session; xSemaphoreTake(s_m, portMAX_DELAY); int c = s_cfg->cur; Net* w = c == TMP ? &s_tmp : c >= 0 && c < NETS ? &s_cfg->n[c] : nullptr; bool go = w && w->kind; if (go) s->n = *w; s_kick = false; if (s->n.kind == ODTPK && s_fall == s_gen) s->n.kind = DMRK; s->gen = s_gen; xSemaphoreGive(s_m);
		if (go) s->run(); else s_link = 0; delete s; }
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
		if (q.op == 1) { if (s_txOn && s_txFd != me) no = "Ya habla otro navegador"; else if (s_busy) no = "Canal ocupado"; else if (!s_tg) no = "Elige antes un TG de DMR"; else if (s_link != 2) no = "La red no esta conectada";
			if (!no) s_txFd = me; else s_txFd.compare_exchange_strong(me, -1);
			char t[80]; httpd_ws_frame_t a = {}; a.final = true; a.type = HTTPD_WS_TYPE_TEXT; a.payload = (uint8_t*)t; a.len = snprintf(t, sizeof t, "{\"tx\":\"%s\"}", no ? no : "ok"); if (!no) xQueueSend(s_txq, &q, 0); return httpd_ws_send_frame(r, &a); }
		if (s_txFd != me) return ESP_OK; if ((q.op == 2 || (q.op == 4 && s_txLen == 120)) && f.len == s_txLen + 2) { memcpy(q.d, b + 2, s_txLen); xQueueSend(s_txq, &q, 0); } else if (q.op == 3) { xQueueSend(s_txq, &q, pdMS_TO_TICKS(100)); s_txFd = -1; }
	}
	return e; }
static void jstr(const cJSON* j, const char* k, char* d, size_t n) { const char* s = cJSON_GetStringValue(cJSON_GetObjectItem(j, k)); if (s) strlcpy(d, s, n); }
static uint32_t jnum(const cJSON* j, const char* k, uint32_t def) { const cJSON* v = cJSON_GetObjectItem(j, k); return cJSON_IsNumber(v) && v->valuedouble >= 0 && v->valuedouble <= 4294967295.0 ? uint32_t(v->valuedouble) : def; }
static esp_err_t netsGet(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK; cJSON* j = cJSON_CreateObject(); xSemaphoreTake(s_m, portMAX_DELAY); cJSON_AddNumberToObject(j, "cur", s_cfg->cur); cJSON_AddNumberToObject(j, "link", s_link); cJSON_AddNumberToObject(j, "via", s_via); { char v[12]; esp_app_get_elf_sha256(v, 9); cJSON_AddStringToObject(j, "ver", v); } cJSON_AddStringToObject(j, "token", s_token); cJSON_AddStringToObject(j, "call", netCall().c_str()); cJSON_AddNumberToObject(j, "max", NETS); cJSON* a = cJSON_AddArrayToObject(j, "nets");
	for (int q = 0; q <= NETS; q++) { int i = q < NETS ? q : TMP; Net& n = q < NETS ? s_cfg->n[q] : s_tmp; if (!n.kind || (i == TMP && s_cfg->cur != TMP)) continue; cJSON* o = cJSON_CreateObject(); cJSON_AddNumberToObject(o, "i", i); cJSON_AddNumberToObject(o, "kind", n.kind); cJSON_AddStringToObject(o, "name", n.name); cJSON_AddStringToObject(o, "host", n.host); cJSON_AddNumberToObject(o, "port", n.port); cJSON_AddStringToObject(o, "call", n.call); cJSON_AddNumberToObject(o, "id", n.id); cJSON_AddNumberToObject(o, "tg", n.tg); cJSON_AddStringToObject(o, "opt", n.opt); char m[2] = {n.module, 0}; cJSON_AddStringToObject(o, "module", m); cJSON_AddBoolToObject(o, "pass", n.pass[0]); cJSON_AddItemToArray(a, o); }
	xSemaphoreGive(s_m); char* s = cJSON_PrintUnformatted(j); cJSON_Delete(j); httpd_resp_set_type(r, "application/json"); httpd_resp_set_hdr(r, "Cache-Control", "no-store"); esp_err_t e = httpd_resp_sendstr(r, s ? s : "{}"); cJSON_free(s); return e;
}
static bool netFrom(const cJSON* j, uint32_t i) {
		Net x = s_cfg->n[i]; x.kind = jnum(j, "kind", x.kind); jstr(j, "name", x.name, sizeof x.name); jstr(j, "host", x.host, sizeof x.host); jstr(j, "call", x.call, sizeof x.call); jstr(j, "pass", x.pass, sizeof x.pass); jstr(j, "opt", x.opt, sizeof x.opt); if (strcmp(x.opt, s_cfg->n[i].opt)) x.tg = 0; x.port = jnum(j, "port", x.port); x.id = jnum(j, "id", x.id); const char* m = cJSON_GetStringValue(cJSON_GetObjectItem(j, "module")); if (m && *m) x.module = *m;
		if (x.kind == ODTPK && !x.tg) x.kind = DMRK;
		if (x.kind > ODTPK || (x.kind && (!x.host[0] || !x.port || !x.call[0] || (x.kind >= DMRK && !x.id) || (x.kind == M17K && (x.module < 'A' || x.module > 'Z'))))) return false; s_cfg->n[i] = x; return true;
}
bool listenSet(const cJSON* j, int i) { if (i < 0 || i >= NETS) return false; xSemaphoreTake(s_m, portMAX_DELAY); bool ok = netFrom(j, i) && save(); xSemaphoreGive(s_m); s_gen++; return ok; }
// {"cur":n} elige red (-1 = ninguna); {"i":n,"kind":...} guarda una; sin "pass" se conserva la que habia.
static esp_err_t netsSet(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK; char b[640]; int n = 0; if (r->content_len >= sizeof b) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Demasiado largo");
	while (n < (int)r->content_len) { int k = httpd_req_recv(r, b + n, r->content_len - n); if (k <= 0) return ESP_FAIL; n += k; } b[n] = 0;
	cJSON* j = cJSON_Parse(b); memset(b, 0, sizeof b); if (!j) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Datos no validos"); bool ok = true; xSemaphoreTake(s_m, portMAX_DELAY);
	if (cJSON_IsTrue(cJSON_GetObjectItem(j, "ptt"))) { Net* w = s_cfg->cur == TMP ? &s_tmp : s_cfg->cur >= 0 ? &s_cfg->n[s_cfg->cur] : nullptr; ok = w && s_via == DMRK && w->tg && s_link == 2; if (ok) s_kick = true; xSemaphoreGive(s_m); cJSON_Delete(j); return ok ? httpd_resp_sendstr(r, "ok") : httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Elige un TG y espera a que conecte"); }
	const cJSON* tn = cJSON_GetObjectItem(j, "tune");
	if (cJSON_IsObject(tn)) {      // {"from":i,"tg":n} con la cuenta de una red DMR guardada, o un reflector completo
		Net x = {}; uint32_t f = jnum(tn, "from", NETS);
		if (f < NETS) { x = s_cfg->n[f]; x.tg = jnum(tn, "tg", 0); ok = (x.kind == DMRK || x.kind == ODTPK) && x.tg > 0 && x.tg <= 16777215; x.kind = ODTPK; x.opt[0] = 0; if (!strstr(x.host, "brandmeister")) snprintf(x.opt, sizeof x.opt, "TS2=%u;", (unsigned)x.tg); }
		else { x.kind = jnum(tn, "kind", 0); jstr(tn, "host", x.host, sizeof x.host); jstr(tn, "call", x.call, sizeof x.call); x.port = jnum(tn, "port", 0); const char* m = cJSON_GetStringValue(cJSON_GetObjectItem(tn, "module")); x.module = m && *m ? *m : 'A'; ok = (x.kind == M17K || x.kind == YSFK) && x.host[0] && x.port && x.call[0] && x.module >= 'A' && x.module <= 'Z'; }
		jstr(tn, "name", x.name, sizeof x.name); if (ok) { s_tmp = x; s_cfg->cur = TMP; }
	}
	if (cJSON_IsTrue(cJSON_GetObjectItem(j, "keep"))) { int k = 0; while (k < NETS && s_cfg->n[k].kind) k++; ok = s_cfg->cur == TMP && k < NETS; if (ok) { s_cfg->n[k] = s_tmp; s_cfg->cur = k; } }
	if (cJSON_HasObjectItem(j, "i")) { uint32_t i = jnum(j, "i", 99); ok = i < NETS && netFrom(j, i); }
	const cJSON* c = cJSON_GetObjectItem(j, "cur"); if (ok && cJSON_IsNumber(c)) { if (c->valueint < -1 || c->valueint >= NETS || (c->valueint >= 0 && !s_cfg->n[c->valueint].kind)) ok = false; else s_cfg->cur = c->valueint; }
	bool st = ok && save(); xSemaphoreGive(s_m); cJSON_Delete(j); if (!ok) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Datos no validos"); if (!st) return httpd_resp_send_err(r, HTTPD_500_INTERNAL_SERVER_ERROR, "Fallo interno de la placa; prueba otra vez"); s_gen++; return httpd_resp_sendstr(r, "ok");
}
// Listas de reflectores: la que se haya subido a la memoria de datos o, si no hay, la que trae el firmware.
extern const char lst_a[] asm("_binary_listas_gz_start"), lst_b[] asm("_binary_listas_gz_end");
static esp_err_t listGet(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK; FILE* f = strcmp(netNs(), "hs") ? nullptr : fopen("/data/listas.gz", "rb"); httpd_resp_set_type(r, "text/plain; charset=utf-8"); httpd_resp_set_hdr(r, "Content-Encoding", "gzip"); if (!f) return httpd_resp_send(r, lst_a, lst_b - lst_a); httpd_resp_set_hdr(r, "Cache-Control", "max-age=3600");
	char* b = (char*)heap_caps_malloc(4096, MALLOC_CAP_SPIRAM); size_t n; esp_err_t e = b ? ESP_OK : ESP_FAIL; while (e == ESP_OK && (n = fread(b, 1, 4096, f)) > 0) e = httpd_resp_send_chunk(r, b, n); fclose(f); free(b); return e == ESP_OK ? httpd_resp_send_chunk(r, nullptr, 0) : ESP_FAIL;
}
static esp_err_t listSet(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK; size_t len = r->content_len, got = 0; if (len < 20 || len > 100000) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Tamano no valido");
	char* b = (char*)heap_caps_malloc(len, MALLOC_CAP_SPIRAM); if (!b) return httpd_resp_send_err(r, HTTPD_500_INTERNAL_SERVER_ERROR, "Fallo interno de la placa; prueba otra vez"); while (got < len) { int k = httpd_req_recv(r, b + got, len - got); if (k <= 0) { free(b); return ESP_FAIL; } got += k; }
	bool ok = b[0] == 0x1f && uint8_t(b[1]) == 0x8b; if (ok) { FILE* f = fopen("/data/listas.tmp", "wb"); ok = f && fwrite(b, 1, len, f) == len; if (f && fclose(f) != 0) ok = false; ok = ok && rename("/data/listas.tmp", "/data/listas.gz") == 0; } free(b); return ok ? httpd_resp_sendstr(r, "ok") : httpd_resp_send_err(r, HTTPD_500_INTERNAL_SERVER_ERROR, "Fallo interno de la placa; prueba otra vez");
}
// Informe del microfono que manda la pagina: solo en RAM, el ultimo.
static std::string s_diag;
static esp_err_t diag(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK; if (r->method == HTTP_GET) { xSemaphoreTake(s_m, portMAX_DELAY); std::string s = s_diag; xSemaphoreGive(s_m); httpd_resp_set_type(r, "application/json"); return httpd_resp_send(r, s.data(), s.size()); }
	if (r->content_len > 4000) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Demasiado largo"); std::string s(r->content_len, 0); size_t n = 0; while (n < s.size()) { int k = httpd_req_recv(r, &s[n], s.size() - n); if (k <= 0) return ESP_FAIL; n += k; }
	xSemaphoreTake(s_m, portMAX_DELAY); s_diag = s; xSemaphoreGive(s_m); return httpd_resp_sendstr(r, "ok");
}
static esp_err_t recGet(httpd_req_t* r) { if (!netAuth(r)) return ESP_OK; Rec& x = s_rec[strstr(r->uri, "rx") ? 1 : 0]; httpd_resp_set_type(r, "application/octet-stream"); return httpd_resp_send(r, (const char*)x.d, x.n * 33); }
static esp_err_t page(httpd_req_t* r) { if (!netOwned()) { httpd_resp_set_status(r, "302 Found"); httpd_resp_set_hdr(r, "Location", "/asistente"); return httpd_resp_send(r, nullptr, 0); } if (!netAuth(r)) return ESP_OK; httpd_resp_set_type(r, "text/html; charset=utf-8"); httpd_resp_set_hdr(r, "Cache-Control", "no-store"); return httpd_resp_send(r, page_a, page_b - page_a); }
static esp_err_t gz(httpd_req_t* r, const char* t, const uint8_t* a, const uint8_t* b) { httpd_resp_set_type(r, t); httpd_resp_set_hdr(r, "Content-Encoding", "gzip"); httpd_resp_set_hdr(r, "Cache-Control", "no-store"); return httpd_resp_send(r, (const char*)a, b - a); }
static esp_err_t js(httpd_req_t* r) { return gz(r, "text/javascript", js_a, js_b); }
static esp_err_t wasm(httpd_req_t* r) { return gz(r, "application/wasm", wasm_a, wasm_b); }
void listenInit() {
	s_m = xSemaphoreCreateMutex(); s_fm = xSemaphoreCreateMutex(); s_rec = (Rec*)heap_caps_calloc(2, sizeof(Rec), MALLOC_CAP_SPIRAM); s_txq = xQueueCreate(24, sizeof(TxMsg)); s_q = xQueueCreateWithCaps(48, sizeof(Msg), MALLOC_CAP_SPIRAM); s_cfg = (Store*)heap_caps_calloc(1, sizeof(Store), MALLOC_CAP_SPIRAM);
	for (int i = 0; i < 32; i++) s_token[i] = "0123456789abcdef"[esp_random() & 15];
	bool ok = load(); nvsStats("al arrancar"); if (!ok) { memset(s_cfg, 0, sizeof *s_cfg); s_cfg->magic = MAGIC; s_cfg->cur = -1; }
	xTaskCreatePinnedToCore(sendTask, "voz", 4096, nullptr, 6, nullptr, 0); xTaskCreatePinnedToCore(listenTask, "escucha", 8192, nullptr, 5, nullptr, 0);
}
void listenStart(httpd_handle_t h) {
	httpd_uri_t w = {"/ws", HTTP_GET, ws, nullptr}; w.is_websocket = true; w.ws_pre_handshake_cb = wsPre; w.ws_post_handshake_cb = wsPost; httpd_register_uri_handler(h, &w);
	const httpd_uri_t u[] = { {"/", HTTP_GET, page, nullptr}, {"/escuchar", HTTP_GET, page, nullptr}, {"/voz.js", HTTP_GET, js, nullptr}, {"/listas.txt", HTTP_GET, listGet, nullptr}, {"/api/diag", HTTP_GET, diag, nullptr}, {"/api/diag", HTTP_POST, diag, nullptr}, {"/api/voz/tx", HTTP_GET, recGet, nullptr}, {"/api/voz/rx", HTTP_GET, recGet, nullptr}, {"/api/listas", HTTP_POST, listSet, nullptr}, {"/voz.wasm", HTTP_GET, wasm, nullptr}, {"/api/nets", HTTP_GET, netsGet, nullptr}, {"/api/nets", HTTP_POST, netsSet, nullptr} }; for (auto& x : u) httpd_register_uri_handler(h, &x);
}
// Quien es el dueno, para el panel: lo dicho en el asistente o, si falta, lo de la primera red.
void listenOwner(std::string& call, uint32_t& id) {
	call = netCall(); id = 0; if (!s_m) return; xSemaphoreTake(s_m, portMAX_DELAY); for (const Net& n : s_cfg->n) { if (!n.kind) continue; if (call.empty()) call = n.call; if (!id && n.kind >= DMRK) id = n.id > 16777215 ? n.id / 100 : n.id; } xSemaphoreGive(s_m);
}
