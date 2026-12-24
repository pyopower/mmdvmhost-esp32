/*
 *   m17ysf - M17 network helpers (callsign base-40, stream packets, CRC).
 *   Copyright (C) 2026 C31AG
 *   SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "M17.h"

#include <cstring>

namespace M17 {

static const char ALPHABET[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-/.";

void encodeCallsign(const std::string& cs, uint8_t* out)
{
	uint64_t value = 0U;
	if (cs == "@ALL") {
		value = 0xFFFFFFFFFFFFULL;
	} else {
		std::string c = cs.substr(0U, 9U);
		for (auto it = c.rbegin(); it != c.rend(); ++it) {
			char ch = *it;
			if (ch >= 'a' && ch <= 'z')
				ch -= 32;
			const char* p = ::strchr(ALPHABET, ch);
			unsigned int idx = (p != nullptr && ch != '\0') ? unsigned(p - ALPHABET) : 0U;
			value = value * 40U + idx;
		}
	}
	for (int i = 5; i >= 0; i--) {
		out[i] = uint8_t(value & 0xFFU);
		value >>= 8;
	}
}

std::string decodeCallsign(const uint8_t* in)
{
	uint64_t value = 0U;
	for (unsigned int i = 0U; i < 6U; i++)
		value = (value << 8) | in[i];

	if (value == 0xFFFFFFFFFFFFULL)
		return "@ALL";
	if (value >= 262144000000000ULL) // 40^9: hash addresses and the like
		return "";

	std::string cs;
	while (value > 0U) {
		cs += ALPHABET[value % 40U];
		value /= 40U;
	}
	while (!cs.empty() && cs.back() == ' ')
		cs.pop_back();
	return cs;
}

uint16_t crc(const uint8_t* data, unsigned int length)
{
	uint16_t crc = 0xFFFFU;
	for (unsigned int i = 0U; i < length; i++) {
		crc ^= uint16_t(data[i]) << 8;
		for (unsigned int b = 0U; b < 8U; b++)
			crc = (crc & 0x8000U) ? uint16_t((crc << 1) ^ 0x5935U) : uint16_t(crc << 1);
	}
	return crc;
}

static bool isVoice3200(uint16_t t)
{
	if (t & 0xF000U) {
		// TYPE as in M17 spec v3: payload in bits 15-12, encryption in bits 11-9
		return ((t >> 12) == 2U) && (((t >> 9) & 0x7U) == 0U);
	}
	// legacy TYPE: bit 0 stream, bits 2-1 data type (2 = voice 3200), bits 4-3 encryption
	return (t & 0x1U) && (((t >> 1) & 0x3U) == 2U) && (((t >> 3) & 0x3U) == 0U);
}

bool parse(const uint8_t* data, unsigned int length, Stream& s)
{
	if (length != PACKET_LENGTH || ::memcmp(data, "M17 ", 4U) != 0)
		return false;

	uint16_t c = uint16_t((data[52] << 8) | data[53]);
	if (crc(data, 52U) != c)
		return false;

	s.sid   = uint16_t((data[4] << 8) | data[5]);
	s.dst   = decodeCallsign(data + 6);
	s.src   = decodeCallsign(data + 12);
	s.voice = isVoice3200(uint16_t((data[18] << 8) | data[19]));
	uint16_t fn = uint16_t((data[34] << 8) | data[35]);
	s.last  = (fn & 0x8000U) != 0U;
	s.fn    = fn & 0x7FFFU;
	s.payload = data + PAYLOAD_OFFSET;
	return true;
}

void build(uint8_t* out, uint16_t sid, const std::string& src, const std::string& dst, uint16_t fn, bool last, const uint8_t* payload16)
{
	::memset(out, 0, PACKET_LENGTH);
	::memcpy(out, "M17 ", 4U);
	out[4] = uint8_t(sid >> 8);
	out[5] = uint8_t(sid);
	encodeCallsign(dst, out + 6);
	encodeCallsign(src, out + 12);
	out[18] = uint8_t(TYPE_VOICE_3200 >> 8);
	out[19] = uint8_t(TYPE_VOICE_3200);
	// META (bytes 20-33) left empty
	fn &= 0x7FFFU;
	if (last)
		fn |= 0x8000U;
	out[34] = uint8_t(fn >> 8);
	out[35] = uint8_t(fn);
	::memcpy(out + PAYLOAD_OFFSET, payload16, 16U);
	uint16_t c = crc(out, 52U);
	out[52] = uint8_t(c >> 8);
	out[53] = uint8_t(c);
}

}
