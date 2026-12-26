// Módem MMDVM en una UART del ESP32. El nombre del puerto es "uart1:TX,RX", o "usb".
#include "UARTController.h"
#include "Log.h"
#include "sdkconfig.h"
#if CONFIG_MMDVM_USB_MODEM
#include "USBModem.h"
#endif
#include "driver/uart.h"
#include <cstdio>
CUARTController::CUARTController(const std::string& d, unsigned int s, bool r) : m_device(d), m_speed(s), m_assertRTS(r), m_fd(-1) {}
CUARTController::CUARTController(unsigned int s, bool r) : m_speed(s), m_assertRTS(r), m_fd(-1) {}
CUARTController::~CUARTController() {}
bool CUARTController::open() {
#if CONFIG_MMDVM_USB_MODEM
	if (m_device == "usb") return usbModemOpen(m_speed);
#endif
	int port = 1, tx = -1, rx = -1;
	if (::sscanf(m_device.c_str(), "uart%d:%d,%d", &port, &tx, &rx) != 3) { LogError("Puerto del modem no valido: %s", m_device.c_str()); return false; }
	uart_config_t c = {}; c.baud_rate = int(m_speed); c.data_bits = UART_DATA_8_BITS; c.parity = UART_PARITY_DISABLE; c.stop_bits = UART_STOP_BITS_1; c.source_clk = UART_SCLK_DEFAULT;
	if (uart_driver_install(uart_port_t(port), 4096, 4096, 0, nullptr, 0) != ESP_OK) return false;
	if (uart_param_config(uart_port_t(port), &c) != ESP_OK || uart_set_pin(uart_port_t(port), tx, rx, -1, -1) != ESP_OK) { uart_driver_delete(uart_port_t(port)); return false; }
	m_fd = port; return true;
}
// Como en Linux: 0 si aún no hay nada, y si ha empezado una trama espera al resto.
int CUARTController::read(unsigned char* b, unsigned int n) {
#if CONFIG_MMDVM_USB_MODEM
	if (m_device == "usb") return usbModemRead(b, n);
#endif
	size_t av = 0; uart_get_buffered_data_len(uart_port_t(m_fd), &av);
	if (av == 0U) return 0;
	unsigned int got = 0U;
	while (got < n) { int r = uart_read_bytes(uart_port_t(m_fd), b + got, n - got, pdMS_TO_TICKS(100)); if (r < 0) return -1; if (r == 0) break; got += r; }
	return int(got);
}
int CUARTController::write(const unsigned char* b, unsigned int n) {
#if CONFIG_MMDVM_USB_MODEM
	if (m_device == "usb") return usbModemWrite(b, n);
#endif
	return uart_write_bytes(uart_port_t(m_fd), b, n);
}
void CUARTController::close() {
#if CONFIG_MMDVM_USB_MODEM
	if (m_device == "usb") return usbModemClose();
#endif
	if (m_fd >= 0) uart_driver_delete(uart_port_t(m_fd)); m_fd = -1; }
