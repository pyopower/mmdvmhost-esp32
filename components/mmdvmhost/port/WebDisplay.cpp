// "Pantalla" de MMDVMHost que guarda la actividad para el panel web.
#include "NullDisplay.h"
#include "Conf.h"
#include "Nextion.h"
#include "ModemSerialPort.h"
#include "Log.h"
#include "port.h"
#include "sdkconfig.h"
#include "esp_timer.h"
#include <cstring>
#include <atomic>
#include <mutex>
#if CONFIG_MMDVM_NEXTION
#include "UARTController.h"
#if CONFIG_MMDVM_USB_MODEM
#include "USBModem.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
// Nextion en el USB de la placa. Todo lo del USB lo hace su tarea: MMDVMHost solo deja los bytes en una cola y no se
// para aunque la pantalla tarde o no este. Si se desenchufa, se vuelve a buscar.
class CUsbScreen : public ISerialPort {
	StreamBufferHandle_t q = nullptr; unsigned baud;
	static void task(void* a) {
		CUsbScreen* s = static_cast<CUsbScreen*>(a); bool ok = false; uint8_t b[64];
		for (;;) {
			if (!ok) { usbModemClose(); ok = usbModemOpen(s->baud, true); if (!ok) { vTaskDelay(pdMS_TO_TICKS(5000)); while (xStreamBufferReceive(s->q, b, sizeof b, 0)) {} continue; } }
			size_t n = xStreamBufferReceive(s->q, b, sizeof b, pdMS_TO_TICKS(100));
			if (n && usbModemWrite(b, n) < 0) ok = false;
			if (ok && usbModemRead(b, sizeof b) < 0) ok = false;      // lo que mande la pantalla no se usa
		}
	}
public:
	CUsbScreen(unsigned speed) : baud(speed) {}
	bool open() override { if (!q) q = xStreamBufferCreate(2048, 1); return q && xTaskCreatePinnedToCore(task, "pantalla", 4096, this, 3, nullptr, 0) == pdPASS; }
	int read(unsigned char*, unsigned int) override { return 0; }
	int write(const unsigned char* b, unsigned int n) override { xStreamBufferSend(q, b, n, 0); return int(n); }
	void close() override {}
};
#endif
// El puerto que pide el .ini: el del modem, dos pines de la placa ("uart2:TX,RX") o el USB.
static ISerialPort* screenPort(const std::string& p, unsigned layout, CModem* modem) {
	const unsigned baud = layout == 4U ? 115200U : 9600U;
	if (p == "modem") return new IModemSerialPort(modem);
	if (p.rfind("uart", 0) == 0) return new CUARTController(p, baud);
#if CONFIG_MMDVM_USB_MODEM
	if (p == "usb") return new CUsbScreen(baud);
#endif
	return nullptr;
}
#endif
static const int N = 60;
static Activity s_a[N]; static unsigned s_n; static std::mutex s_m;
static Station s_st; static std::atomic<unsigned> s_ver{1};
static unsigned nowS() { return unsigned(esp_timer_get_time() / 1000000); }
static void cp(char* d, size_t n, const char* s) { ::strlcpy(d, s ? s : "", n); }
static StationNames s_names;
// La Nextion solo entiende ASCII: las vocales con acento, la enie y la cedilla se quedan sin el.
static std::string plain(const std::string& s) {
	static const char T[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty"; std::string o;
	for (size_t i = 0; i < s.size(); i++) { unsigned char c = s[i]; if (c == 0xC3 && i + 1 < s.size()) o += T[(unsigned char)s[++i] & 0x3F]; else if (c >= 32 && c < 127) o += char(c); }
	return o;
}
class CWebDisplay : public CNullDisplay {
public:
	CDisplay* scr = nullptr;      // la Nextion del modem, si la hay: recibe lo mismo que la web, con indicativo en vez de ID
private:
	// Lo que se esta viendo en la Nextion: [1] y [2] los slots de DMR, [0] P25 o NXDN. El nombre puede llegar despues.
	struct Shown { bool on = false, done = false, ta = false, group = false; char mode = 0, type[4] = ""; unsigned dest = 0; std::string src, dst; } sh[3]; unsigned wait = 0;
	void show(unsigned i, bool first) {
		Shown& s = sh[i]; std::string call, name; const bool found = s_names && s_names(s.src.c_str(), s.mode == 'N', call, name); if (!first && !found) return;
		s.done = found; const std::string who = found ? call : s.src;
		if (s.mode == 'D') { scr->writeDMR(i, who, s.group, s.dst, s.type);
			if (found && !s.ta) { std::string t = plain(name.empty() ? call : call + " " + name).substr(0, 30); scr->writeDMRTA(i, (const unsigned char*)t.c_str(), s.type); } }
		else if (s.mode == 'P') scr->writeP25(who.c_str(), s.group, s.dest, s.type); else scr->writeNXDN(who.c_str(), s.group, s.dest, s.type);
	}
	void call(unsigned i, char mode, const std::string& src, bool g, const std::string& dst, unsigned dest, const char* type) {
		if (!scr || i > 2) return; Shown& s = sh[i]; s.on = true; s.ta = false; s.mode = mode; s.src = src; s.group = g; s.dst = dst; s.dest = dest; cp(s.type, sizeof s.type, type); show(i, true);
	}
	Activity* cur(const char* m, unsigned slot) { for (unsigned i = s_n; i > 0 && i + N > s_n; i--) { Activity& a = s_a[(i - 1) % N]; if (a.active && a.slot == slot && !::strcmp(a.mode, m)) return &a; } return nullptr; }
	void start(const char* m, unsigned slot, const char* src, const char* dst, const char* o) {
		std::lock_guard<std::mutex> l(s_m); end_(m, slot);
		Activity& a = s_a[s_n++ % N]; a = Activity(); cp(a.mode, sizeof a.mode, m); cp(a.src, sizeof a.src, src); cp(a.dst, sizeof a.dst, dst); cp(a.origin, sizeof a.origin, o); a.slot = slot; a.active = true; a.startS = nowS(); s_ver++; }
	void end_(const char* m, unsigned slot) { if (Activity* a = cur(m, slot)) { a->active = false; a->durS = nowS() - a->startS; s_ver++; } }
	void end(const char* m, unsigned slot = 0) { std::lock_guard<std::mutex> l(s_m); end_(m, slot); }
	void ber(const char* m, float b, unsigned slot = 0) { std::lock_guard<std::mutex> l(s_m); if (Activity* a = cur(m, slot)) a->ber = b; }
	void rssi(const char* m, unsigned char r, unsigned slot = 0) { std::lock_guard<std::mutex> l(s_m); if (Activity* a = cur(m, slot)) a->rssi = -int(r); }
	static std::string ten(const char* p) { std::string s(p, ::strnlen(p, 10)); while (!s.empty() && s.back() == ' ') s.pop_back(); return s; }
	static std::string tg(bool g, unsigned d) { return (g ? "TG " : "") + std::to_string(d); }
protected:
	void writeDStarInt(const char* a, const char* b, const char* y, const char* t, const char* rf) override { if (scr) scr->writeDStar(a, b, y, t, rf); start("D-Star", 0, (std::string(a, 8) + "/" + std::string(b, 4)).c_str(), std::string(y, 8).c_str(), t); }
	void clearDStarInt() override { if (scr) scr->clearDStar(); end("D-Star"); }  void writeDStarBERInt(float b) override { if (scr) scr->writeDStarBER(b); ber("D-Star", b); }  void writeDStarRSSIInt(unsigned char r) override { if (scr) scr->writeDStarRSSI(r); rssi("D-Star", r); }
	void writeDMRInt(unsigned s, const std::string& a, bool g, const std::string& d, const char* t) override { call(s, 'D', a, g, d, 0, t); start("DMR", s, a.c_str(), ((g ? "TG " : "") + d).c_str(), t); }
	void writeDMRTAInt(unsigned s, const unsigned char* ta, const char* ty) override { if (scr) { if (s <= 2 && ta && *ta) sh[s].ta = true; scr->writeDMRTA(s, ta, ty); } std::lock_guard<std::mutex> l(s_m); if (ta) if (Activity* a = cur("DMR", s)) cp(a->ta, sizeof a->ta, (const char*)ta), s_ver++; }
	void clearDMRInt(unsigned s) override { if (s <= 2) sh[s].on = false; if (scr) scr->clearDMR(s); end("DMR", s); }  void writeDMRBERInt(unsigned s, float b) override { if (scr) scr->writeDMRBER(s, b); ber("DMR", b, s); }  void writeDMRRSSIInt(unsigned s, unsigned char r) override { if (scr) scr->writeDMRRSSI(s, r); rssi("DMR", r, s); }
	void writeFusionInt(const char* a, const char* d, unsigned char dg, const char* t, const char* o) override { if (scr) scr->writeFusion(a, d, dg, t, o); start("YSF", 0, ten(a).c_str(), ten(d).c_str(), t); }      // 10 letras, sin cero al final
	void clearFusionInt() override { if (scr) scr->clearFusion(); end("YSF"); }  void writeFusionBERInt(float b) override { if (scr) scr->writeFusionBER(b); ber("YSF", b); }  void writeFusionRSSIInt(unsigned char r) override { if (scr) scr->writeFusionRSSI(r); rssi("YSF", r); }
	void writeP25Int(const char* a, bool g, unsigned d, const char* t) override { call(0, 'P', a, g, "", d, t); start("P25", 0, a, tg(g, d).c_str(), t); }
	void clearP25Int() override { sh[0].on = false; if (scr) scr->clearP25(); end("P25"); }  void writeP25BERInt(float b) override { if (scr) scr->writeP25BER(b); ber("P25", b); }  void writeP25RSSIInt(unsigned char r) override { if (scr) scr->writeP25RSSI(r); rssi("P25", r); }
	void writeNXDNInt(const char* a, bool g, unsigned d, const char* t) override { call(0, 'N', a, g, "", d, t); start("NXDN", 0, a, tg(g, d).c_str(), t); }
	void clearNXDNInt() override { sh[0].on = false; if (scr) scr->clearNXDN(); end("NXDN"); }  void writeNXDNBERInt(float b) override { if (scr) scr->writeNXDNBER(b); ber("NXDN", b); }  void writeNXDNRSSIInt(unsigned char r) override { if (scr) scr->writeNXDNRSSI(r); rssi("NXDN", r); }
	void writeM17Int(const char* a, const char* d, const char* t) override { if (scr) scr->writeM17(a, d, t); start("M17", 0, a, d, t); }
	void clearM17Int() override { if (scr) scr->clearM17(); end("M17"); }  void writeM17BERInt(float b) override { if (scr) scr->writeM17BER(b); ber("M17", b); }  void writeM17RSSIInt(unsigned char r) override { if (scr) scr->writeM17RSSI(r); rssi("M17", r); }
	void writePOCSAGInt(uint32_t ric, const std::string& m) override { if (scr) scr->writePOCSAG(ric, m); start("POCSAG", 0, std::to_string(ric).c_str(), m.c_str(), "N"); }
	void clearPOCSAGInt() override { if (scr) scr->clearPOCSAG(); end("POCSAG"); }
	void setIdleInt() override { if (scr) scr->setIdle(); }  void setLockoutInt() override { if (scr) scr->setLockout(); }
	void setErrorInt(const char* t) override { if (scr) scr->setError(t); }  void setQuitInt() override { if (scr) scr->setQuit(); }
	void setFMInt() override { if (scr) scr->setFM(); }  void writeCWInt() override { if (scr) scr->writeCW(); }
	void clockInt(unsigned int ms) override { if (!scr) return; scr->clock(ms); wait += ms; if (wait < 500) return; wait = 0; for (unsigned i = 0; i < 3; i++) if (sh[i].on && !sh[i].done) show(i, false); }
};
CDisplay* CDisplay::createDisplay(const CConf& c, CModem* modem) {
	{ std::lock_guard<std::mutex> l(s_m); cp(s_st.call, sizeof s_st.call, c.getCallsign().c_str()); s_st.id = c.getDMRId(); s_st.rx = c.getRXFrequency(); s_st.tx = c.getTXFrequency(); s_st.duplex = c.getDuplex(); s_st.sfr = c.getDMRSFR();
	  s_st.dstar = c.getDStarEnabled(); s_st.dmr = c.getDMREnabled(); s_st.ysf = c.getFusionEnabled(); s_st.p25 = c.getP25Enabled(); s_st.nxdn = c.getNXDNEnabled(); s_st.m17 = c.getM17Enabled(); s_ver++; }
	CWebDisplay* d = new CWebDisplay; d->open();
#if CONFIG_MMDVM_NEXTION
	if (ISerialPort* port = screenPort(c.getNextionPort(), c.getNextionScreenLayout(), modem)) {
		CDisplay* n = new CNextion(c.getCallsign(), c.getDMRId(), port, c.getNextionBrightness(), c.getNextionDisplayClock(), c.getNextionUTC(), c.getNextionIdleBrightness(), c.getNextionScreenLayout(), c.getTXFrequency(), c.getRXFrequency(), false);
		if (n->open()) { d->scr = n; LogMessage("Pantalla Nextion en %s, diseno %u", c.getNextionPort().c_str(), c.getNextionScreenLayout()); }
	}
#endif
	return d; }
void stationNames(StationNames f) { s_names = f; }
Station stationGet() { std::lock_guard<std::mutex> l(s_m); return s_st; }
void stationFirmware(const char* f) { std::lock_guard<std::mutex> l(s_m); cp(s_st.fw, sizeof s_st.fw, f); s_ver++; }
void netActivity(const char* m, unsigned slot, const char* src, const char* dst, const char* ta, bool on) {
	std::lock_guard<std::mutex> l(s_m); Activity* c = nullptr; for (unsigned i = s_n; i > 0 && i + N > s_n; i--) { Activity& a = s_a[(i - 1) % N]; if (a.active && a.slot == slot && !::strcmp(a.mode, m)) { c = &a; break; } }
	if (ta) { if (c) cp(c->ta, sizeof c->ta, ta); s_ver++; return; }
	if (c) { c->active = false; c->durS = nowS() - c->startS; }
	if (on) { Activity& a = s_a[s_n++ % N]; a = Activity(); cp(a.mode, sizeof a.mode, m); cp(a.src, sizeof a.src, src); cp(a.dst, sizeof a.dst, dst); cp(a.origin, sizeof a.origin, "N"); a.slot = slot; a.active = true; a.startS = nowS(); }
	s_ver++;
}
unsigned activityVersion() { return s_ver; }
void activitySnapshot(std::function<void(const Activity&)> cb) { std::lock_guard<std::mutex> l(s_m); for (unsigned i = s_n; i > 0 && i + N > s_n; i--) cb(s_a[(i - 1) % N]); }
