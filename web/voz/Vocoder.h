/*
 *   m17ysf - Codec2 3200 and AMBE+2 (mbelib-neo) by software, plus YSF V/D mode 2 voice channel packing.
 *   Copyright (C) 2026 C31AG
 *   SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include <cstdint>

extern "C" {
#include <mbelib-neo/mbelib.h>
}


const unsigned int PCM_SAMPLES = 160U; // 20 ms at 8 kHz, for both vocoders

class CAMBE2 {
public:
	CAMBE2();
	~CAMBE2();
	void resetEncoder();
	void resetDecoder();
	void encode(const int16_t* pcm, char ambe_d[49]);
	void decode(const char ambe_d[49], int16_t* pcm);
private:
	mbe_ambe2450_encoder* m_enc;
	mbe_parms m_encCur, m_encPrev, m_encSpare;
	mbe_parms m_decCur, m_decPrev, m_decEnh;
};

// IMBE 7200x4400 decoder, for YSF VW (Voice FR mode). Receive only: the bridge always transmits DN.
class CIMBE {
public:
	CIMBE();
	void reset();
	// imbe_fr as mbelib's 8x23 bit planes, still whitened and with FEC; returns the corrected error count
	int decode(const char imbe_fr[8][23], int16_t* pcm);
private:
	mbe_parms m_cur, m_prev, m_enh;
};

namespace VW {
// The 90-byte Voice FR payload holds 5 IMBE frames of 18 bytes (144 bits); in the frame with FN 0 the first
// three hold data, and only sections 3 and 4 hold voice.
void readIMBE(const uint8_t* payload, unsigned int n, char imbe_fr[8][23]);
}

namespace VD2 {
// The 90-byte V/D mode 2 payload (after sync and FICH) holds 5 x (DCH 5 bytes + VCH 13 bytes).
void readVCH(const uint8_t* payload, unsigned int n, char ambe_d[49]);
void writeVCH(uint8_t* payload, unsigned int n, const char ambe_d[49]);
}

void applyGain(int16_t* pcm, unsigned int n, float gain);
