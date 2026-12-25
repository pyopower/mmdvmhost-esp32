// SPDX-License-Identifier: GPL-2.0-or-later
// Formato de los mensajes: YSFGateway/WiresX.cpp, Copyright (C) 2016-2025 Jonathan Naylor G4KLX.
// Las salas son los reflectores YSF de nuestra lista: la red WIRES-X de Yaesu es cerrada y no se toca.
#include "wiresx.h"
#include "listen.h"
#include "modem.h"
#include "net.h"
#include "port.h"
#include "Sync.h"
#include "YSFDefines.h"
#include "YSFFICH.h"
#include "YSFPayload.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "miniz.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
static int s_fd = -1; static std::atomic<bool> s_busy{false}, s_old{false};
static uint8_t sum(const uint8_t* d, size_t n) { uint8_t s = 0; while (n--) s += *d++; return s; }
static int64_t ms() { return esp_timer_get_time() / 1000; }
static void to(const uint8_t* d, size_t l, int port) { sockaddr_in a = {}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = htons(port); sendto(s_fd, d, l, 0, (sockaddr*)&a, sizeof a); }
void wiresxToRf(const uint8_t* d, size_t l) { if (s_fd >= 0 && !s_busy) to(d, l, 3200); }
void wiresxReload() { s_old = true; }
// ---- la lista: lineas "Y;numero;nombre;texto;servidor;puerto"
struct Room { const char *id, *name, *desc, *host; uint16_t port; };
static char* s_txt; static std::vector<Room> s_r;
static bool load() {
	if (s_txt && !s_old) return !s_r.empty(); s_old = false; s_r.clear(); free(s_txt); s_txt = nullptr;
	size_t n = 0; uint8_t* z = listenList(n); if (!z) return false; size_t out = n > 18 ? z[n - 4] | z[n - 3] << 8 | z[n - 2] << 16 | size_t(z[n - 1]) << 24 : 0;
	tinfl_decompressor* t = (tinfl_decompressor*)heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM); if (out && out < 600000) s_txt = (char*)heap_caps_malloc(out + 1, MALLOC_CAP_SPIRAM); bool ok = false;
	if (t && s_txt && z[3] == 0) { tinfl_init(t); size_t a = n - 18, b = out; ok = tinfl_decompress(t, z + 10, &a, (mz_uint8*)s_txt, (mz_uint8*)s_txt, &b, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF) == TINFL_STATUS_DONE && b == out; }
	free(t); free(z); if (!ok) { free(s_txt); s_txt = nullptr; return false; } s_txt[out] = 0;
	for (char* p = s_txt; p && *p;) { char* e = strchr(p, '\n'); if (e) *e = 0; if (p[0] == 'Y' && p[1] == ';') { char* f[5]; int k = 0; for (char* q = p + 1; q && k < 5; q = strchr(q, ';')) { *q++ = 0; f[k++] = q; } if (k == 5 && strlen(f[0]) == 5) s_r.push_back({f[0], f[1], f[2], f[3], uint16_t(atoi(f[4]))}); } p = e ? e + 1 : nullptr; }
	std::sort(s_r.begin(), s_r.end(), [](const Room& a, const Room& b) { return strcasecmp(a.name, b.name) < 0; });
	// Las guardadas en la placa, las primeras: en la lista completa el walkie solo llega a 999.
	std::stable_partition(s_r.begin(), s_r.end(), [](const Room& r) { return listenSaved(r.host, r.port); });
	printf("### wires-x: %u salas\n", (unsigned)s_r.size()); return !s_r.empty();
}
static const Room* byId(const char* id) { for (auto& r : s_r) if (!memcmp(r.id, id, 5)) return &r; return nullptr; }
static const Room* now(Room& tmp, std::string& name) { std::string h; uint16_t p; if (!listenYsf(h, p, name)) return nullptr; for (auto& r : s_r) if (h == r.host && p == r.port) return &r; tmp = {"00000", name.c_str(), "", "", p}; return &tmp; }
// ---- respuestas
static uint8_t s_h1[20], s_h2[20], s_h3[20], s_head[35], s_seq; static std::string s_node, s_id; static std::vector<uint8_t> s_out;
static void field(uint8_t* d, const char* s, size_t n, bool up = false) { for (size_t i = 0; i < n; i++) { uint8_t c = *s ? *s++ : ' '; if (c < 32 || c > 126) c = '?'; d[i] = up ? toupper(c) : c; } }
static void identity() {
	std::string call = netCall(); uint32_t h = 0; if (call.empty()) listenOwner(call, h); h = 0; for (char c : call) { h += c; h += h << 10; h ^= h >> 6; } h += h << 3; h ^= h >> 11; h += h << 15; char b[8]; snprintf(b, sizeof b, "%05u", unsigned(h % 100000)); s_id = b; s_node = call.substr(0, 7) + "-ND";
	memset(s_h1, '*', 20); memset(s_h2, ' ', 20); memset(s_h3, ' ', 20); field(s_h1 + 10, s_node.c_str(), 10); field(s_h2, call.c_str(), 10); memcpy(s_h3, b, 5); memcpy(s_h3 + 15, b, 5);
	memcpy(s_head, "YSFD", 4); field(s_head + 4, call.c_str(), 10); field(s_head + 14, s_node.c_str(), 10); field(s_head + 24, "ALL", 10); s_head[34] = 0;
}
static uint8_t parts(size_t left) { return left > 220 ? 7 : left > 180 ? 6 : left > 140 ? 5 : left > 100 ? 4 : left > 60 ? 3 : left > 20 ? 2 : 1; }
static void reply(const uint8_t* d, size_t len) {
	uint8_t bt = 0; if (len > 260) { bt = 1 + (len - 260) / 259; len += bt; } if (len > 20) len = ((len - 20 + 39) / 40) * 40 + 20; else len = 20;
	uint8_t b[155]; memcpy(b, s_head, 35); CSync::addYSFSync(b + 35); static const uint8_t raw[] = {0x20, 0x00, 0x01, 0x00}; CYSFFICH f; CYSFPayload p; uint8_t seq = 0, ft = parts(len), fn = 0, bn = 0; size_t o = 0;
	auto put = [&](uint8_t end) { f.encode(b + 35); b[34] = seq | end; seq += 2; s_out.insert(s_out.end(), b, b + 155); };
	f.setRaw(raw); f.setFI(YSF_FI_HEADER); f.setBT(bt); f.setFT(ft); p.writeDataFRModeData1(s_h1, b + 35); p.writeDataFRModeData2(s_h2, b + 35); put(0); f.setFI(YSF_FI_COMMUNICATIONS);
	while (o < len) {
		if (fn == 0) { ft = parts(len - o); p.writeDataFRModeData1(s_h1, b + 35); p.writeDataFRModeData2(s_h2, b + 35); }
		else if (fn == 1) { p.writeDataFRModeData1(s_h3, b + 35); if (!bn) { p.writeDataFRModeData2(d + o, b + 35); o += 20; } else { uint8_t t[20] = {}; memcpy(t + 1, d + o, 19); p.writeDataFRModeData2(t, b + 35); o += 19; } }
		else { p.writeDataFRModeData1(d + o, b + 35); p.writeDataFRModeData2(d + o + 20, b + 35); o += 40; }
		f.setFT(ft); f.setFN(fn); f.setBT(bt); f.setBN(bn); put(0); if (++fn >= 8) { fn = 0; bn++; }
	}
	f.setFI(YSF_FI_TERMINATOR); f.setFN(fn); f.setBN(bn); p.writeDataFRModeData1(s_h1, b + 35); p.writeDataFRModeData2(s_h2, b + 35); put(1);
}
static uint8_t s_d[1200];
static void begin(uint8_t code) { memset(s_d, 0, sizeof s_d); s_d[0] = s_seq++; s_d[1] = 0x5D; s_d[2] = code; s_d[3] = 0x5F; s_d[4] = 0x26; }
static void finish(size_t n) { s_d[n] = 0x03; s_d[n + 1] = sum(s_d, n + 1); reply(s_d, n + 2); }
// code: 0x51 estado (DX), 0x41 conectar o desconectar. st: 0 fallo, 2 sin sala, 3 en una sala
static void status(uint8_t code, char st, const Room* r) {
	begin(code); size_t n = code == 0x51 ? 127 : 89; memset(s_d + 5, ' ', n - 5); field(s_d + 5, s_id.c_str(), 5); field(s_d + 10, s_node.c_str(), 10); field(s_d + 20, "MMDVM ESP32", 14); s_d[34] = '1'; s_d[35] = st; memcpy(s_d + 57, "000", 3);
	if (r) { field(s_d + 36, r->id, 5); field(s_d + 41, r->name, 16, true); field(s_d + 70, r->desc, 14); }
	if (code == 0x51) { Station s = stationGet(); unsigned o = s.tx >= s.rx ? s.tx - s.rx : s.rx - s.tx; char f[40]; snprintf(f, sizeof f, "%05u.%03u000%c%03u.%06u", s.tx / 1000000, (s.tx % 1000000 + 500) / 1000 % 1000, s.tx >= s.rx ? '-' : '+', o / 1000000, o % 1000000); field(s_d + 84, f, 23); }
	else if (r) memcpy(s_d + 84, "00000", 5);
	finish(n);
}
static void rows(const std::vector<const Room*>& v, size_t start, bool search) {
	begin(0x46); s_d[5] = search ? '0' : '2'; s_d[6] = search ? (v.empty() ? '1' : '2') : '1'; field(s_d + 7, s_id.c_str(), 5); field(s_d + 12, s_node.c_str(), 10);
	if (search && v.empty()) { memcpy(s_d + 22, "100000\r", 7); finish(29); return; }
	unsigned total = std::min<size_t>(v.size(), 999); char b[8]; snprintf(b, sizeof b, search ? "1%02u%03u" : "%03u%03u", 20u, total); memcpy(s_d + 22, b, 6); s_d[28] = '\r'; memset(s_d + 29, ' ', 1000);
	for (size_t k = 0; k < 20; k++) { uint8_t* d = s_d + 29 + 50 * k; d[49] = '\r'; if (start + k >= v.size()) continue; const Room& r = *v[start + k]; d[0] = search ? '1' : '5'; field(d + 1, r.id, 5); field(d + 6, r.name, 16, true); memcpy(d + 22, "000", 3); field(d + 35, r.desc, 14); }
	finish(1029);
}
static bool has(const char* h, const std::string& q) { return std::search(h, h + strlen(h), q.begin(), q.end(), [](char a, char b) { return toupper((uint8_t)a) == toupper((uint8_t)b); }) != h + strlen(h); }
static size_t from(const uint8_t* c) { char b[4] = {char(c[0]), char(c[1]), char(c[2]), 0}; int n = atoi(b); return n > 0 ? n - 1 : 0; }
// ---- pedidos: c es el mensaje entero, con el numero de serie delante
static void command(const uint8_t* c) {
	if (c[1] != 0x5D || c[3] != 0x5F) return; identity(); bool ok = load(); Room t; std::string nm; const uint8_t* a = c + 5; std::vector<const Room*> v; s_out.clear();
	switch (c[2]) {
	case 0x71: { const Room* r = now(t, nm); status(0x51, r ? '3' : '2', r); break; }
	case 0x66:
		if (a[0] == '0' && a[1] == '1') { for (auto& r : s_r) v.push_back(&r); rows(v, from(a + 2), false); }
		else if (a[0] == '1' && a[1] == '1') { std::string q((const char*)a + 5, 16); while (!q.empty() && (q.back() == ' ' || !q.back())) q.pop_back(); if (!q.empty()) for (auto& r : s_r) if (has(r.name, q) || has(r.desc, q) || has(r.id, q)) v.push_back(&r); rows(v, from(a + 2), true); }
		break;
	case 0x67: { char b[3] = {char(a[5]), char(a[6]), 0}; int n = std::min(atoi(b), 20); if (n <= 0) return; for (int i = 0; i < n; i++) if (const Room* r = byId((const char*)a + 7 + 5 * i)) v.push_back(r); rows(v, 0, false); break; }
	case 0x23: { const Room* r = ok ? byId((const char*)a) : nullptr; bool y = r && listenTuneYsf(r->host, r->port, r->name); status(0x41, y ? '3' : '0', y ? r : nullptr); break; }
	case 0x2A: listenLeaveYsf(); status(0x41, '2', nullptr); break;
	default: return;
	}
	printf("### wires-x: pedido %02X, %u tramas de respuesta\n", c[2], unsigned(s_out.size() / 155));
}
static void task(void*) {
	static uint8_t cmd[300]; uint32_t have = 0; bool data = false; int64_t next = 0; size_t sent = 0; uint8_t b[200];
	for (;;) {
		int l = recv(s_fd, b, sizeof b, 0); int64_t t = ms();
		if (l == 155 && !memcmp(b, "YSFD", 4)) {
			CYSFFICH f; bool ok = f.decode(b + 35); if (ok) data = f.getDT() == YSF_DT_DATA_FR_MODE;
			if (!data) to(b, l, WX_PORT);      // los datos no salen al reflector: solo se atiende WIRES-X
			else if (ok && f.getFI() == YSF_FI_COMMUNICATIONS && f.getBN() == 0) {
				uint8_t fn = f.getFN(), ft = f.getFT(); CYSFPayload p; bool r = false;
				if (fn == 1) { have = 0; r = p.readDataFRModeData2(b + 35, cmd); } else if (fn >= 2 && fn <= 7) r = p.readDataFRModeData1(b + 35, cmd + (fn - 2) * 40 + 20) && p.readDataFRModeData2(b + 35, cmd + (fn - 2) * 40 + 40);
				if (r) have |= 1u << fn;
				if (fn && fn == ft && have == ((2u << ft) - 2)) { have = 0; for (int i = (fn - 1) * 40 + 19; i > 0; i--) if (cmd[i] == 0x03) { if (sum(cmd, i + 1) == cmd[i + 1] || i == (fn - 1) * 40 + 19) { memset(cmd + i, ' ', sizeof cmd - i); if (!s_busy) { command(cmd); sent = 0; if (!s_out.empty()) { s_busy = true; next = ms() + 1000; } } } break; } }
			}
		}
		if (s_busy && t >= next) { if (sent + 155 <= s_out.size()) { to(s_out.data() + sent, 155, 3200); sent += 155; next += 90; if (next < t) next = t + 90; } else { s_out.clear(); s_out.shrink_to_fit(); s_busy = false; } }
	}
}
void wiresxStart() {
	if (!modemOn() || s_fd >= 0) return; int s = socket(AF_INET, SOCK_DGRAM, 0); sockaddr_in a = {}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); a.sin_port = htons(4200); timeval w = {0, 20000};
	if (s < 0 || bind(s, (sockaddr*)&a, sizeof a) != 0) { if (s >= 0) close(s); printf("### wires-x: puerto ocupado\n"); return; } setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &w, sizeof w); s_fd = s; xTaskCreatePinnedToCore(task, "wiresx", 5120, nullptr, 5, nullptr, 0);
}
