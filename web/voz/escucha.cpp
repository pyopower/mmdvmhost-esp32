// Decodificador de voz para el navegador. SPDX-License-Identifier: GPL-2.0-or-later
// Entra una trama tal como llega de la red y sale PCM de 8 kHz.
#include "Vocoder.h"
#include "c2/codec2.h"
#include "ysf/YSFDefines.h"
#include "ysf/YSFFICH.h"
#include "ysf/YSFPayload.h"
#include <cstring>
#include <memory>
static uint8_t s_in[512]; static int16_t s_pcm[1600];
static std::unique_ptr<CCodec2> s_c3200, s_c1600; static mbe_parms s_cur, s_prev, s_enh; static CIMBE s_imbe;
static int ambeFrame(const char fr[4][24], int16_t* out) { char d[49]; mbe_process_result r; mbe_initProcessResult(&r); int e = mbe_processAmbe3600x2450Frame(out, &r, fr, d, &s_cur, &s_prev, &s_enh); if (e < 0) memset(out, 0, 320); return e; }
static void ambeData(const char d[49], int16_t* out) { mbe_process_result r; mbe_initProcessResult(&r); if (mbe_processAmbe2450Data(out, &r, d, &s_cur, &s_prev, &s_enh) < 0) memset(out, 0, 320); }
static const uint8_t rW[36] = {0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,2,0,2,0,2,0,2,0,2,0,2,0,2}, rX[36] = {23,10,22,9,21,8,20,7,19,6,18,5,17,4,16,3,15,2,14,1,13,0,12,10,11,9,10,8,9,7,8,6,7,5,6,4};
static const uint8_t rY[36] = {0,2,0,2,0,2,0,2,0,3,0,3,1,3,1,3,1,3,1,3,1,3,1,3,1,3,1,3,1,3,1,3,1,3,1,3}, rZ[36] = {5,3,4,2,3,1,2,0,1,13,0,12,22,11,21,10,20,9,19,8,18,7,17,6,16,5,15,4,14,3,13,2,12,1,11,0};
static inline int bit(const uint8_t* p, unsigned i) { return p[i >> 3] >> (7 - (i & 7)) & 1; }
static int s_err; static int16_t s_mic[800]; static uint8_t s_out[120]; static mbe_imbe4400_encoder* s_ie; static mbe_ambe2400_encoder* s_de; static mbe_parms s_dcur, s_dprev, s_dspare; static mbe_parms s_icur, s_iprev, s_ispare, s_p25c, s_p25p, s_p25e; static char s_call[11] = "          "; static int s_fn; static std::unique_ptr<CAMBE2> s_enc; static std::unique_ptr<CCodec2> s_ce;
static void ysfFich(int fi, int fn) { CYSFFICH f; uint8_t z[6] = {}; f.load(z); f.setFI(fi); f.setCS(2); f.setFN(fn); f.setFT(7); f.setDT(YSF_DT_VD_MODE2); f.encode(s_out); }
static void put(uint8_t* p, unsigned i, int v) { if (v) p[i >> 3] |= 0x80 >> (i & 7); }
extern "C" {
uint8_t* v_in() { return s_in; }
int16_t* v_pcm() { return s_pcm; }
int v_err() { return s_err; }
void v_reset() { s_c3200 = std::make_unique<CCodec2>(true); s_c1600 = std::make_unique<CCodec2>(false); mbe_initMbeParms(&s_cur, &s_prev, &s_enh); s_imbe.reset(); mbe_initMbeParms(&s_p25c, &s_p25p, &s_p25e); s_err = 0; }
// Voz del microfono, 8 kHz en v_mic(): M17 320 muestras -> 16 bytes, YSF 800 -> trama de 120, DMR 480 -> 33, P25 480 -> 33 (3 IMBE), NXDN 640 -> 28 (4 AMBE+2), D-Star 480 -> 27 (3 AMBE). Sale en v_out().
int16_t* v_mic() { return s_mic; }
uint8_t* v_out() { return s_out; }
char* v_call() { return s_call; }
void v_ereset() { s_enc = std::make_unique<CAMBE2>(); s_ce = std::make_unique<CCodec2>(true); s_fn = 0; if (!s_ie) s_ie = mbe_imbe4400EncoderAlloc(); mbe_imbe4400EncoderReset(s_ie); if (!s_de) s_de = mbe_ambe2400EncoderAlloc(); mbe_ambe2400EncoderReset(s_de); mbe_initMbeParms(&s_dcur, &s_dprev, &s_dspare); mbe_initMbeParms(&s_icur, &s_iprev, &s_ispare); }
// Cabecera (0) o final (1) de YSF
int v_ysfend(int term) {
	memset(s_out, 0, 120); memcpy(s_out, YSF_SYNC_BYTES, YSF_SYNC_LENGTH_BYTES); ysfFich(term ? YSF_FI_TERMINATOR : YSF_FI_HEADER, 0); uint8_t a[20], b[20]; memset(a, '*', 10); memcpy(a + 10, s_call, 10); memset(b, ' ', 20); CYSFPayload p; p.writeHeader(s_out, a, b); return 120;
}
int v_encode(int kind) {
	if (!s_enc) v_ereset(); memset(s_out, 0, sizeof s_out);
	if (kind == 1) { s_ce->codec2_encode(s_out, s_mic); s_ce->codec2_encode(s_out + 8, s_mic + 160); return 16; }
	if (kind == 2) {
		memcpy(s_out, YSF_SYNC_BYTES, YSF_SYNC_LENGTH_BYTES); uint8_t dch[10]; int fn = s_fn; s_fn = (s_fn + 1) % 8; memset(dch, ' ', 10);
		if (fn == 0) memset(dch, '*', 10); else if (fn == 1) memcpy(dch, s_call, 10); else if (fn == 2) memcpy(dch, "ALL       ", 10); else if (fn == 5) memset(dch + 5, '*', 5); else if (fn > 5) memset(dch, 0, 10);
		CYSFPayload p; p.writeVDMode2Data(s_out, dch); for (int k = 0; k < 5; k++) { char d[49]; s_enc->encode(s_mic + 160 * k, d); VD2::writeVCH(s_out + YSF_SYNC_LENGTH_BYTES + YSF_FICH_LENGTH_BYTES, k, d); } ysfFich(YSF_FI_COMMUNICATIONS, fn); return 120;
	}
	if (kind == 5) { for (int k = 0; k < 3; k++) { char d[88] = {}; if (mbe_encodeImbe4400ParmsShort(s_ie, s_mic + 160 * k, d, &s_icur, &s_iprev) < 0) return 0; mbe_moveMbeParms(&s_icur, &s_iprev); for (int i = 0; i < 88; i++) put(s_out, 88 * k + i, d[i]); } return 33; }
	if (kind == 7) { for (int k = 0; k < 3; k++) { char d[49] = {}, fr[4][24] = {}; if (mbe_encodeAmbe2400ParmsShort(s_de, s_mic + 160 * k, d, &s_dcur, &s_dprev) < 0) return 0; mbe_moveMbeParms(&s_dcur, &s_dprev); mbe_encodeAmbe3600x2400Frame(d, fr); mbe_encodeDStarDVData(fr, s_out + 9 * k); } return 27; }
	if (kind == 6) { for (int k = 0; k < 4; k++) { char d[49]; s_enc->encode(s_mic + 160 * k, d); for (int i = 0; i < 49; i++) put(s_out + 14 * (k >> 1), 49 * (k & 1) + i, d[i]); } return 28; }
	for (int k = 0; k < 3; k++) { char d[49], fr[4][24] = {}; s_enc->encode(s_mic + 160 * k, d); mbe_encodeAmbe3600x2450Frame(d, fr); for (int j = 0; j < 36; j++) { unsigned o = k * 72 + 2 * j; if (o >= 108) o += 48; if (fr[rW[j]][rX[j]]) s_out[o >> 3] |= 0x80 >> (o & 7); o++; if (fr[rY[j]][rZ[j]]) s_out[o >> 3] |= 0x80 >> (o & 7); } }
	return 33;
}
// 5 = P25 (tramas de 11), 6 = NXDN (mitades de 14, con dos voces cada una); 1 = M17 (tipo, 2 bytes, y 16 de voz), 2 = YSF (trama de 120), 3 = DMR (rafaga de 33)
int v_decode(int kind, int len) {
	if (!s_c3200) v_reset();
	if (kind == 1 && len == 18) {
		unsigned t = s_in[0] << 8 | s_in[1]; bool v3 = t & 0xF000; if (v3 ? (t >> 9 & 7) : (t >> 3 & 3)) return 0;   // cifrado
		unsigned d = v3 ? t >> 12 : t >> 1 & 3; if (d == 2) { s_c3200->codec2_decode(s_pcm, s_in + 2); s_c3200->codec2_decode(s_pcm + 160, s_in + 10); return 320; }
		if (d == 3) { s_c1600->codec2_decode(s_pcm, s_in + 2); return 320; } return 0;
	}
	if (kind == 2 && len == 120) {
		CYSFFICH f; if (!f.decode(s_in) || f.getFI() != YSF_FI_COMMUNICATIONS) return 0; const uint8_t* p = s_in + YSF_SYNC_LENGTH_BYTES + YSF_FICH_LENGTH_BYTES; int n = 0;
		if (f.getDT() == YSF_DT_VOICE_FR_MODE) { for (unsigned i = f.getFN() == 0 ? 3 : 0; i < 5; i++, n += 160) { char b[8][23]; VW::readIMBE(p, i, b); s_err = s_imbe.decode(b, s_pcm + n); } }
		else if (f.getDT() == YSF_DT_VD_MODE2) { for (unsigned i = 0; i < 5; i++, n += 160) { char b[49]; VD2::readVCH(p, i, b); ambeData(b, s_pcm + n); } }
		return n;
	}
	if (kind == 3 && len == 33) {
		for (int k = 0; k < 3; k++) { char fr[4][24] = {}; for (int i = 0; i < 36; i++) { unsigned o = k * 72 + 2 * i; if (o >= 108) o += 48; fr[rW[i]][rX[i]] = bit(s_in, o); fr[rY[i]][rZ[i]] = bit(s_in, o + 1); } int e = ambeFrame(fr, s_pcm + 160 * k); s_err = e; } return 480;
	}
	if (kind == 7 && len % 9 == 0 && len <= 81) { int n = 0; for (int k = 0; k < len / 9; k++, n += 160) { char fr[4][24], d[49]; mbe_decodeDStarDVData(s_in + 9 * k, fr); mbe_process_result r; mbe_initProcessResult(&r); int e = mbe_processAmbe3600x2400Frame(s_pcm + n, &r, fr, d, &s_cur, &s_prev, &s_enh); if (e < 0) memset(s_pcm + n, 0, 320); else s_err = e; } return n; }
	if (kind == 5 && len % 11 == 0 && len <= 99) { int n = 0; for (int k = 0; k < len / 11; k++, n += 160) { char d[88]; for (int i = 0; i < 88; i++) d[i] = bit(s_in, 88 * k + i); mbe_process_result r; mbe_initProcessResult(&r); if (mbe_processImbe4400Data(s_pcm + n, &r, d, &s_p25c, &s_p25p, &s_p25e) < 0) memset(s_pcm + n, 0, 320); } return n; }
	if (kind == 6 && len % 14 == 0 && len <= 28) { int n = 0; for (int k = 0; k < len / 7; k++, n += 160) { char d[49]; for (int i = 0; i < 49; i++) d[i] = bit(s_in + 14 * (k >> 1), 49 * (k & 1) + i); ambeData(d, s_pcm + n); } return n; }
	return 0;
}
}
