// SPDX-License-Identifier: GPL-2.0-or-later
// La direccion que ensena la pantalla Nextion: la IP de la WiFi o, si aun no la hay, el nombre.
#include "NetworkInfo.h"
#include "esp_netif.h"
#include <cstdio>

CNetworkInfo::CNetworkInfo() {}
CNetworkInfo::~CNetworkInfo() {}

void CNetworkInfo::getNetworkInterface(unsigned char* info) {
	esp_netif_t* n = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
	esp_netif_ip_info_t ip = {};
	if (n && esp_netif_get_ip_info(n, &ip) == ESP_OK && ip.ip.addr) snprintf((char*)info, 100, IPSTR, IP2STR(&ip.ip));
	else snprintf((char*)info, 100, "mmdvm.local");
}
