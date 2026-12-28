// SPDX-License-Identifier: GPL-2.0-or-later
// Módem MMDVM por USB: la placa hace de host. Vale para CDC-ACM (STM32 con USB propio, Arduino Due)
// y para los conversores CH340, CP210x y FTDI. El puerto USB deja de servir de consola.
#include "sdkconfig.h"
#if CONFIG_MMDVM_USB_MODEM
#include "USBModem.h"
#include "Log.h"
#include "esp_intr_alloc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "usb/cdc_acm_host.h"
#include "usb/usb_host.h"
#include "usb/vcp_ch34x.h"
#include "usb/vcp_cp210x.h"
#include "usb/vcp_ftdi.h"

static cdc_acm_dev_hdl_t s_dev;
static StreamBufferHandle_t s_rx;
static volatile bool s_gone;      // desenchufado, o se ha perdido algo: CModem cierra y vuelve a abrir

static void usbEvents(void*) {
	for (;;) { uint32_t flags; usb_host_lib_handle_events(portMAX_DELAY, &flags); if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) usb_host_device_free_all(); }
}

// Si la cola se llena se ha perdido parte de una trama: no se sigue con lo que quede. Las lecturas dan error y, al no
// haber respuesta del modem, CModem lo cierra y lo vuelve a abrir (con la cola vacia).
static bool onData(const uint8_t* data, size_t len, void*) {
	if (s_gone) return true;
	if (xStreamBufferSend(s_rx, data, len, 0) != len) { s_gone = true; LogWarning("USB: se llena la cola del modem, se reabre"); }
	return true;
}

static void onEvent(const cdc_acm_host_dev_event_data_t* e, void*) {
	if (e->type == CDC_ACM_HOST_DEVICE_DISCONNECTED) { s_gone = true; LogWarning("USB: desenchufado"); }
}

// Una sola vez: el host USB se queda instalado hasta el reinicio.
static bool install() {
	static bool host, cdc;
	if (!s_rx) s_rx = xStreamBufferCreate(4096, 1);
	if (!s_rx) return false;
	if (!host) {
		usb_host_config_t c = {}; c.intr_flags = ESP_INTR_FLAG_LEVEL1;
		if (usb_host_install(&c) != ESP_OK) return false;
		host = true;
		xTaskCreate(usbEvents, "usb", 4096, nullptr, 12, nullptr);
	}
	if (!cdc) cdc = cdc_acm_host_install(nullptr) == ESP_OK;
	return cdc;
}

bool usbModemOpen(unsigned int speed, bool screen) {
	if (!install()) { LogError("USB: no se puede arrancar el host"); return false; }

	cdc_acm_host_device_config_t c = {};
	c.connection_timeout_ms = 1000; c.out_buffer_size = 512; c.in_buffer_size = 512;
	c.event_cb = onEvent; c.data_cb = onData;

	s_gone = false; xStreamBufferReset(s_rx);

	// Primero los conversores conocidos; si no, cualquier equipo con un puerto CDC.
	bool cdcOnly = false;
	if (ch34x_vcp_open(CH34X_PID_AUTO, 0, &c, &s_dev) != ESP_OK && cp210x_vcp_open(CP210X_PID_AUTO, 0, &c, &s_dev) != ESP_OK && ftdi_vcp_open(FTDI_PID_AUTO, 0, &c, &s_dev) != ESP_OK) {
		if (cdc_acm_host_open(CDC_HOST_ANY_VID, CDC_HOST_ANY_PID, 0, &c, &s_dev) != ESP_OK) { s_dev = nullptr; if (!screen) LogError("USB: no se encuentra ningun modem"); return false; }
		cdcOnly = true;
	}

	cdc_acm_line_coding_t line = {}; line.dwDTERate = speed; line.bDataBits = 8;
	esp_err_t e = cdc_acm_host_line_coding_set(s_dev, &line);
	// Como al abrir el puerto en Linux. Un CDC sin UART detras puede no admitir estas dos ordenes.
	esp_err_t l = cdc_acm_host_set_control_line_state(s_dev, true, true);
	if (!cdcOnly && (e != ESP_OK || l != ESP_OK)) { LogError("USB: no se puede configurar el puerto serie"); usbModemClose(); return false; }

	LogMessage(screen ? "USB: pantalla abierta" : "USB: modem abierto");
	return true;
}

// Como la UART: 0 si aún no hay nada, y si ha empezado una trama espera al resto.
int usbModemRead(unsigned char* buffer, unsigned int length) {
	if (!s_dev || s_gone) return -1;
	if (xStreamBufferIsEmpty(s_rx)) return 0;
	unsigned int got = 0U;
	while (got < length) { size_t n = xStreamBufferReceive(s_rx, buffer + got, length - got, pdMS_TO_TICKS(100)); if (n == 0U) break; got += n; }
	return int(got);
}

int usbModemWrite(const unsigned char* buffer, unsigned int length) {
	if (!s_dev || s_gone) return -1;
	for (unsigned int sent = 0U; sent < length; ) {
		unsigned int n = length - sent > 512U ? 512U : length - sent;
		if (cdc_acm_host_data_tx_blocking(s_dev, buffer + sent, n, 200) != ESP_OK) return -1;
		sent += n;
	}
	return int(length);
}

void usbModemClose() {
	if (s_dev) cdc_acm_host_close(s_dev);
	s_dev = nullptr;
}
#endif
