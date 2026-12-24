/*
 *   m17ysf - Codec2 3200 and AMBE+2 (mbelib-neo) by software, plus YSF V/D mode 2 voice channel packing.
 *   Copyright (C) 2026 C31AG
 *   The V/D mode 2 tables and bit layout come from MMDVM_CM's ModeConv.cpp:
 *     Copyright (C) 2010,2014,2016,2018 Jonathan Naylor G4KLX, (C) 2016 Mathias Weyland HB9FRV,
 *     (C) 2018 Andy Uribe CA6JAU. GPL-2.0-or-later.
 *   SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "Vocoder.h"


#include <cmath>
#include <cstring>
#include <cstdlib>

// ---------------------------------------------------------------- AMBE+2 (mbelib-neo)

CAMBE2::CAMBE2() :
m_enc(mbe_ambe2450EncoderAlloc())
{
	if (m_enc == nullptr)
		std::abort();
	resetEncoder();
	resetDecoder();
}

CAMBE2::~CAMBE2()
{
	mbe_ambe2450EncoderFree(m_enc);
}

void CAMBE2::resetEncoder()
{
	mbe_ambe2450EncoderReset(m_enc);
	mbe_initMbeParms(&m_encCur, &m_encPrev, &m_encSpare);
}

void CAMBE2::resetDecoder()
{
	mbe_initMbeParms(&m_decCur, &m_decPrev, &m_decEnh);
}

void CAMBE2::encode(const int16_t* pcm, char ambe_d[49])
{
	if (mbe_encodeAmbe2450ParmsShort(m_enc, pcm, ambe_d, &m_encCur, &m_encPrev) < 0) {
		resetEncoder();
		::memset(ambe_d, 0, 49U);
		return;
	}
	mbe_moveMbeParms(&m_encCur, &m_encPrev);
}

void CAMBE2::decode(const char ambe_d[49], int16_t* pcm)
{
	mbe_process_result result;
	mbe_initProcessResult(&result);
	if (mbe_processAmbe2450Data(pcm, &result, ambe_d, &m_decCur, &m_decPrev, &m_decEnh) < 0)
		::memset(pcm, 0, PCM_SAMPLES * sizeof(int16_t));
}

// ---------------------------------------------------------------- IMBE (mbelib-neo)

CIMBE::CIMBE()
{
	reset();
}

void CIMBE::reset()
{
	mbe_initMbeParms(&m_cur, &m_prev, &m_enh);
}

int CIMBE::decode(const char imbe_fr[8][23], int16_t* pcm)
{
	char imbe_d[88];
	mbe_process_result result;
	mbe_initProcessResult(&result);
	int rc = mbe_processImbe7200x4400Frame(pcm, &result, imbe_fr, imbe_d, &m_cur, &m_prev, &m_enh);
	if (rc < 0)
		::memset(pcm, 0, PCM_SAMPLES * sizeof(int16_t));
	return rc;
}

// ---------------------------------------------------------------- YSF V/D mode 2

static const unsigned char BIT_MASK[] = {0x80U, 0x40U, 0x20U, 0x10U, 0x08U, 0x04U, 0x02U, 0x01U};
#define WRITE_BIT(p,i,b) p[(i)>>3] = (b) ? (p[(i)>>3] | BIT_MASK[(i)&7]) : (p[(i)>>3] & ~BIT_MASK[(i)&7])
#define READ_BIT(p,i)    ((p[(i)>>3] & BIT_MASK[(i)&7]) != 0)

static const unsigned int INTERLEAVE_TABLE_26_4[] = {
	0U, 4U,  8U, 12U, 16U, 20U, 24U, 28U, 32U, 36U, 40U, 44U, 48U, 52U, 56U, 60U, 64U, 68U, 72U, 76U, 80U, 84U, 88U, 92U, 96U, 100U,
	1U, 5U,  9U, 13U, 17U, 21U, 25U, 29U, 33U, 37U, 41U, 45U, 49U, 53U, 57U, 61U, 65U, 69U, 73U, 77U, 81U, 85U, 89U, 93U, 97U, 101U,
	2U, 6U, 10U, 14U, 18U, 22U, 26U, 30U, 34U, 38U, 42U, 46U, 50U, 54U, 58U, 62U, 66U, 70U, 74U, 78U, 82U, 86U, 90U, 94U, 98U, 102U,
	3U, 7U, 11U, 15U, 19U, 23U, 27U, 31U, 35U, 39U, 43U, 47U, 51U, 55U, 59U, 63U, 67U, 71U, 75U, 79U, 83U, 87U, 91U, 95U, 99U, 103U};

static const unsigned char WHITENING_DATA[] = {0x93U, 0xD7U, 0x51U, 0x21U, 0x9CU, 0x2FU, 0x6CU, 0xD0U, 0xEFU, 0x0FU,
	0xF8U, 0x3DU, 0xF1U, 0x73U, 0x20U, 0x94U, 0xEDU, 0x1EU, 0x7CU, 0xD8U};

// Voice channel layout (104 bits, before whitening and interleaving):
//   bits 0-80:  27 bits sent three times each: ambe_d[0..26] (C0 12 bits, C1 12 bits, first 3 bits of C2)
//   bits 81-102: ambe_d[27..48] once
//   bit 103: 0
// The 49 bits are in mbelib's ambe_d order (C0, C1, C2, C3, MSB first), the order YSF2DMR's a/b/c words use.

namespace VD2 {

void readVCH(const uint8_t* payload, unsigned int n, char ambe_d[49])
{
	const unsigned int offset = 40U + n * 144U; // skip the DCH of section n
	uint8_t vch[13U];
	::memset(vch, 0, sizeof(vch));
	for (unsigned int i = 0U; i < 104U; i++) {
		bool s = READ_BIT(payload, offset + INTERLEAVE_TABLE_26_4[i]);
		WRITE_BIT(vch, i, s);
	}
	for (unsigned int i = 0U; i < 13U; i++)
		vch[i] ^= WHITENING_DATA[i];

	for (unsigned int i = 0U; i < 27U; i++) {
		// majority vote of the three copies
		unsigned int v = unsigned(READ_BIT(vch, 3U * i)) + unsigned(READ_BIT(vch, 3U * i + 1U)) + unsigned(READ_BIT(vch, 3U * i + 2U));
		ambe_d[i] = (v >= 2U) ? 1 : 0;
	}
	for (unsigned int i = 0U; i < 22U; i++)
		ambe_d[27U + i] = READ_BIT(vch, 81U + i) ? 1 : 0;
}

void writeVCH(uint8_t* payload, unsigned int n, const char ambe_d[49])
{
	uint8_t vch[13U];
	::memset(vch, 0, sizeof(vch));
	for (unsigned int i = 0U; i < 27U; i++) {
		bool s = ambe_d[i] != 0;
		WRITE_BIT(vch, 3U * i + 0U, s);
		WRITE_BIT(vch, 3U * i + 1U, s);
		WRITE_BIT(vch, 3U * i + 2U, s);
	}
	for (unsigned int i = 0U; i < 22U; i++)
		WRITE_BIT(vch, 81U + i, ambe_d[27U + i] != 0);

	for (unsigned int i = 0U; i < 13U; i++)
		vch[i] ^= WHITENING_DATA[i];

	const unsigned int offset = 40U + n * 144U;
	for (unsigned int i = 0U; i < 104U; i++) {
		bool s = READ_BIT(vch, i);
		WRITE_BIT(payload, offset + INTERLEAVE_TABLE_26_4[i], s);
	}
}

}

// ---------------------------------------------------------------- YSF Voice FR (VW)

// IMBE interleaving in YSF Voice FR, the same as P25's, from MMDVM_CM's YSF2P25 ModeConv.cpp (GPL-2.0-or-later).
static const unsigned int IMBE_INTERLEAVE[] = {
	0,  7, 12, 19, 24, 31, 36, 43, 48, 55, 60, 67, 72, 79, 84, 91,  96, 103, 108, 115, 120, 127, 132, 139,
	1,  6, 13, 18, 25, 30, 37, 42, 49, 54, 61, 66, 73, 78, 85, 90,  97, 102, 109, 114, 121, 126, 133, 138,
	2,  9, 14, 21, 26, 33, 38, 45, 50, 57, 62, 69, 74, 81, 86, 93,  98, 105, 110, 117, 122, 129, 134, 141,
	3,  8, 15, 20, 27, 32, 39, 44, 51, 56, 63, 68, 75, 80, 87, 92,  99, 104, 111, 116, 123, 128, 135, 140,
	4, 11, 16, 23, 28, 35, 40, 47, 52, 59, 64, 71, 76, 83, 88, 95, 100, 107, 112, 119, 124, 131, 136, 143,
	5, 10, 17, 22, 29, 34, 41, 46, 53, 58, 65, 70, 77, 82, 89, 94, 101, 106, 113, 118, 125, 130, 137, 142};

namespace VW {

void readIMBE(const uint8_t* payload, unsigned int n, char imbe_fr[8][23])
{
	const uint8_t* data = payload + n * 18U;
	bool bit[144U];
	for (unsigned int i = 0U; i < 144U; i++)
		bit[i] = READ_BIT(data, IMBE_INTERLEAVE[i]);

	// Code words in transmission order: c0-c3 Golay(23,12), c4-c6 Hamming(15,11), c7 7 bits.
	// mbelib keeps each word's first bit at the highest index of its row.
	::memset(imbe_fr, 0, 8U * 23U);
	unsigned int k = 0U;
	for (unsigned int w = 0U; w < 8U; w++) {
		unsigned int len = (w < 4U) ? 23U : (w < 7U) ? 15U : 7U;
		for (unsigned int j = 0U; j < len; j++)
			imbe_fr[w][len - 1U - j] = bit[k++] ? 1 : 0;
	}
}

}

void applyGain(int16_t* pcm, unsigned int n, float gain)
{
	if (gain == 1.0F)
		return;
	for (unsigned int i = 0U; i < n; i++) {
		float v = float(pcm[i]) * gain;
		if (v > 32767.0F) v = 32767.0F;
		if (v < -32768.0F) v = -32768.0F;
		pcm[i] = int16_t(std::lrint(v));
	}
}
