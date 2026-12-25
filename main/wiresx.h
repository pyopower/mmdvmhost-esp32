#pragma once
#include <cstdint>
#include <cstddef>
// Tecla WIRES-X del walkie. Atiende el puerto YSF de MMDVMHost: responde a los pedidos y pasa la voz a la escucha por WX_PORT.
static const int WX_PORT = 4201;
void wiresxStart();                              // solo con modem
void wiresxToRf(const uint8_t* d, size_t l);     // de la red al walkie; calla mientras sale una respuesta
void wiresxReload();                             // hay lista nueva
