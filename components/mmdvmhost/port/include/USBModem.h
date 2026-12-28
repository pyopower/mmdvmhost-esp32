// SPDX-License-Identifier: GPL-2.0-or-later
// Módem MMDVM por USB (USBModem.cpp). Lo usa UARTController cuando el puerto se llama "usb".
#pragma once
bool usbModemOpen(unsigned int speed, bool screen = false);      // screen: lo que hay en el USB es la Nextion
int usbModemRead(unsigned char* buffer, unsigned int length);
int usbModemWrite(const unsigned char* buffer, unsigned int length);
void usbModemClose();
