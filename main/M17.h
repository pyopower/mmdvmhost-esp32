/*
 *   m17ysf - M17 network helpers (callsign base-40, stream packets, CRC).
 *   Copyright (C) 2026 C31AG
 *   SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include <cstdint>
#include <string>

namespace M17 {

const unsigned int PACKET_LENGTH = 54U;   // "M17 " stream packet, as mrefd sends it to simple clients
const unsigned int PAYLOAD_OFFSET = 36U;  // two Codec2 3200 frames, 8 bytes each
const uint16_t     TYPE_VOICE_3200 = 0x0005U; // legacy TYPE: stream, voice 3200, no encryption, CAN 0

// Encode a callsign (up to 9 characters of " A-Z0-9-/.") in 6 bytes; "@ALL" is the broadcast address.
void encodeCallsign(const std::string& cs, uint8_t* out);
std::string decodeCallsign(const uint8_t* in);

uint16_t crc(const uint8_t* data, unsigned int length);

// What a received "M17 " packet says.
struct Stream {
	uint16_t sid;
	uint16_t fn;     // without the end-of-stream bit
	bool     last;   // end-of-stream bit
	bool     voice;  // Codec2 3200, not encrypted
	std::string src;
	std::string dst;
	const uint8_t* payload; // 16 bytes
};

bool parse(const uint8_t* data, unsigned int length, Stream& s);

// Build a 54-byte "M17 " packet carrying two Codec2 3200 frames.
void build(uint8_t* out, uint16_t sid, const std::string& src, const std::string& dst, uint16_t fn, bool last, const uint8_t* payload16);

}
