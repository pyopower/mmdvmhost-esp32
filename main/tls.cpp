// SPDX-License-Identifier: GPL-2.0-or-later
#include "tls.h"
#include "net.h"
#include "esp_heap_caps.h"
#include "esp_https_server.h"
#include "esp_random.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/ecp.h"
#include "mbedtls/pk.h"
#include "mbedtls/x509_crt.h"
#include <cstdio>
#include <cstring>
#include <string>
static const char* OWN = "/data/tls-propio.pem"; static const char* USR = "/data/tls.pem";      // certificado(s) y clave, en PEM
static int rnd(void*, unsigned char* p, size_t n) { esp_fill_random(p, n); return 0; }
static std::string load(const char* f) { std::string s; if (FILE* i = fopen(f, "rb")) { char b[512]; size_t n; while ((n = fread(b, 1, sizeof b, i)) > 0 && s.size() < 16000) s.append(b, n); fclose(i); } return s; }
static bool store(const char* f, const std::string& s) { std::string t = std::string(f) + ".tmp"; FILE* o = fopen(t.c_str(), "wb"); if (!o) return false; bool ok = fwrite(s.data(), 1, s.size(), o) == s.size(); if (fclose(o) != 0) ok = false; return ok && rename(t.c_str(), f) == 0; }
// Que se lea, y que la clave sea la de ese certificado.
static bool valid(const std::string& s) {
	if (s.empty()) return false; mbedtls_x509_crt c; mbedtls_pk_context k; mbedtls_x509_crt_init(&c); mbedtls_pk_init(&k); const unsigned char* p = (const unsigned char*)s.c_str(); size_t n = s.size() + 1;
	bool ok = mbedtls_x509_crt_parse(&c, p, n) == 0 && mbedtls_pk_parse_key(&k, p, n, nullptr, 0, rnd, nullptr) == 0 && mbedtls_pk_check_pair(&c.pk, &k, rnd, nullptr) == 0; mbedtls_x509_crt_free(&c); mbedtls_pk_free(&k); return ok;
}
// Cada placa genera su clave la primera vez: nunca va dentro del firmware.
static std::string generate() {
	mbedtls_pk_context k; mbedtls_x509write_cert w; mbedtls_pk_init(&k); mbedtls_x509write_crt_init(&w); std::string out; unsigned char ser[16]; esp_fill_random(ser, sizeof ser); ser[0] = (ser[0] & 0x7f) | 1;
	mbedtls_x509_san_list san = {}; san.node.type = MBEDTLS_X509_SAN_DNS_NAME; san.node.san.unstructured_name.p = (unsigned char*)"mmdvm.local"; san.node.san.unstructured_name.len = 11;
	char* b = (char*)heap_caps_malloc(4096, MALLOC_CAP_SPIRAM); if (!b) return out;
	mbedtls_x509write_crt_set_version(&w, MBEDTLS_X509_CRT_VERSION_3); mbedtls_x509write_crt_set_md_alg(&w, MBEDTLS_MD_SHA256);
	if (mbedtls_pk_setup(&k, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) == 0 && mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(k), rnd, nullptr) == 0) {
		mbedtls_x509write_crt_set_subject_key(&w, &k); mbedtls_x509write_crt_set_issuer_key(&w, &k);
		if (mbedtls_x509write_crt_set_subject_name(&w, "CN=mmdvm.local,O=MMDVM ESP32") == 0 && mbedtls_x509write_crt_set_issuer_name(&w, "CN=mmdvm.local,O=MMDVM ESP32") == 0 && mbedtls_x509write_crt_set_serial_raw(&w, ser, sizeof ser) == 0
			&& mbedtls_x509write_crt_set_validity(&w, "20260101000000", "20360101000000") == 0 && mbedtls_x509write_crt_set_basic_constraints(&w, 0, -1) == 0 && mbedtls_x509write_crt_set_subject_alternative_name(&w, &san) == 0
			&& mbedtls_x509write_crt_pem(&w, (unsigned char*)b, 4096, rnd, nullptr) == 0) { std::string c = b; if (mbedtls_pk_write_key_pem(&k, (unsigned char*)b, 4096) == 0) out = c + b; }
	}
	memset(b, 0, 4096); free(b); mbedtls_x509write_crt_free(&w); mbedtls_pk_free(&k); return out;
}
httpd_handle_t tlsStart() {
	static std::string pem; pem = load(USR); if (!valid(pem)) { pem = load(OWN); if (!valid(pem)) { pem = generate(); if (!valid(pem) || !store(OWN, pem)) { printf("### https: no se pudo crear el certificado\n"); return nullptr; } printf("### https: certificado nuevo de esta placa\n"); } }
	httpd_ssl_config_t c = HTTPD_SSL_CONFIG_DEFAULT(); c.httpd.max_uri_handlers = 40; c.httpd.max_open_sockets = 6; c.httpd.core_id = 0; c.httpd.send_wait_timeout = 3; c.servercert = c.prvtkey_pem = (const uint8_t*)pem.c_str(); c.servercert_len = c.prvtkey_len = pem.size() + 1;
	httpd_handle_t h = nullptr; esp_err_t e = httpd_ssl_start(&h, &c); printf("### https: %s\n", esp_err_to_name(e)); return e == ESP_OK ? h : nullptr;
}
// Certificado del usuario: certificado, intermedios y clave seguidos. Vacio = volver al propio.
static esp_err_t set(httpd_req_t* r) {
	if (!netAuth(r)) return ESP_OK; if (r->content_len > 12000) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Demasiado largo");
	std::string s(r->content_len, 0); size_t n = 0; while (n < s.size()) { int k = httpd_req_recv(r, &s[n], s.size() - n); if (k <= 0) return ESP_FAIL; n += k; }
	if (s.empty()) remove(USR); else if (!valid(s)) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "El certificado o la clave no valen, o no son pareja"); else if (!store(USR, s)) return httpd_resp_send_500(r);
	httpd_resp_sendstr(r, "Guardado, reiniciando"); vTaskDelay(pdMS_TO_TICKS(800)); esp_restart(); return ESP_OK;
}
void tlsRegister(httpd_handle_t h) { const httpd_uri_t u = {"/api/tls", HTTP_POST, set, nullptr}; httpd_register_uri_handler(h, &u); }
