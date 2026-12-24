// Log de MMDVMHost: a la consola y a un anillo en RAM para la web. Nunca a flash.
#include "Log.h"
#include "port.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <sys/time.h>
static const int LINES = 64, WIDTH = 240;
static char (*s_ring)[WIDTH];
static unsigned s_head;
static std::mutex s_m;
static unsigned s_level = 2U;
void stationFirmware(const char*);
bool LogInitialise(bool, const std::string&, const std::string&, unsigned int, unsigned int level, bool) { s_level = level; return true; }
void LogFinalise() {}
void Log(unsigned int level, const char* fmt, ...) {
	if (s_level == 0U || level < s_level) return;
	char b[WIDTH]; struct timeval tv; ::gettimeofday(&tv, nullptr); struct tm tm; ::gmtime_r(&tv.tv_sec, &tm);
	int n = ::snprintf(b, sizeof b, "%c: %04d-%02d-%02d %02d:%02d:%02d.%03d ", " DMIWEF"[level < 7 ? level : 6], tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, int(tv.tv_usec / 1000));
	va_list v; va_start(v, fmt); ::vsnprintf(b + n, sizeof b - n, fmt, v); va_end(v);
	if (const char* d = ::strstr(b + n, "MMDVM protocol version:")) if ((d = ::strstr(d, "description: "))) stationFirmware(d + 13);
	::puts(b);
	std::lock_guard<std::mutex> l(s_m);
	if (!s_ring) s_ring = (char(*)[WIDTH])::calloc(LINES, WIDTH);
	if (s_ring) ::strcpy(s_ring[s_head++ % LINES], b);
}
void logSnapshot(std::string& out) {
	std::lock_guard<std::mutex> l(s_m);
	for (unsigned i = s_head > LINES ? s_head - LINES : 0; i < s_head; i++) { out += s_ring[i % LINES]; out += '\n'; }
}
