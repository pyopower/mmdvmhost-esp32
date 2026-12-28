#pragma once
#include <string>
#include <functional>
// Lo que el panel enseña de la actividad del hotspot.
struct Activity { char mode[8]; char src[40]; char dst[24]; char ta[40]; char origin[4]; unsigned slot; bool active; float ber; int rssi; unsigned startS; unsigned durS; };
void activitySnapshot(std::function<void(const Activity&)> cb);   // de más nueva a más vieja
void logSnapshot(std::string& out);                              // últimas líneas del log
struct Station { char call[12]; unsigned id, rx, tx; bool duplex, sfr, dstar, dmr, ysf, p25, nxdn, m17; char loc[24]; char fw[160]; };
Station stationGet();
void netActivity(const char* mode, unsigned slot, const char* src, const char* dst, const char* ta, bool on);   // escucha sin modem
// Indicativo y nombre de un ID (lo pone la aplicacion): no espera, devuelve false si aun no lo sabe.
typedef bool (*StationNames)(const char* id, bool nxdn, std::string& call, std::string& name);
void stationNames(StationNames f);
unsigned activityVersion();                                       // cambia con cada novedad
int mmdvmhost_main(int argc, char** argv);
