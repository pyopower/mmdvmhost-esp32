#include "port.h"
#include "web.h"
#include "net.h"
#include "modem.h"
#include "listen.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_littlefs.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include <cstring>
#include <sys/stat.h>
extern const char ini_a[] asm("_binary_MMDVM_ini_start"), ini_b[] asm("_binary_MMDVM_ini_end");
int g_cpu[2];      // uso de cada nucleo en los ultimos 10 s, para /api/sys
static TaskHandle_t s_host;
static void hostTask(void*) {
	char a0[] = "MMDVMHost", a1[24]; char* av[] = { a0, a1, nullptr }; strlcpy(a1, modemIni(), sizeof a1);
	int r; do { r = mmdvmhost_main(2, av); printf("### MMDVMHost ha terminado: %d\n", r); vTaskDelay(pdMS_TO_TICKS(10000)); } while (modemOn());      // con modem se reintenta: puede estar sin enchufar
	s_host = nullptr; vTaskDelete(nullptr);
}
// Si quien reinicia es el usuario al guardar ajustes, la version nueva funciona: sin esto, hacerlo en los primeros segundos la deshacia.
static void onRestart() {
	const esp_partition_t* r = esp_ota_get_running_partition(); esp_ota_img_states_t st;
	if (esp_ota_get_boot_partition() == r && esp_ota_get_state_partition(r, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) esp_ota_mark_app_valid_cancel_rollback();
}
extern "C" void app_main() {
	setvbuf(stdout, nullptr, _IOLBF, 256);
	esp_err_t e = nvs_flash_init(); if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) { nvs_flash_erase(); nvs_flash_init(); }
	esp_vfs_littlefs_conf_t f = {}; f.base_path = "/data"; f.partition_label = "storage"; f.format_if_mount_failed = true; ESP_ERROR_CHECK(esp_vfs_littlefs_register(&f));
	{ // El de fabrica, siempre al dia con el firmware: solo se escribe si ha cambiado.
		size_t l = ini_b - ini_a, i = 0; int c = 0; FILE* o = fopen("/data/MMDVM.ini", "r"); if (o) { while ((c = fgetc(o)) != EOF && i < l && c == (unsigned char)ini_a[i]) i++; fclose(o); }
		if ((!o || c != EOF || i != l) && (o = fopen("/data/MMDVM.ini", "w"))) { fwrite(ini_a, 1, l, o); fclose(o); } }
	ESP_ERROR_CHECK(esp_netif_init()); ESP_ERROR_CHECK(esp_event_loop_create_default());
	netStart(); modemInit(); webStart(); listenRadio();
	esp_register_shutdown_handler(onRestart);
	xTaskCreatePinnedToCore(hostTask, "mmdvmhost", 24576, nullptr, 10, &s_host, 1);
	bool valid = false; uint32_t idle0 = 0, idle1 = 0; int64_t t0 = esp_timer_get_time();
	for (int k = 0;; k++) {
		vTaskDelay(pdMS_TO_TICKS(10000));
		if (!valid && (netUp() || k >= 6)) { valid = true; esp_ota_mark_app_valid_cancel_rollback(); }
		uint32_t i0 = ulTaskGetIdleRunTimeCounterForCore(0), i1 = ulTaskGetIdleRunTimeCounterForCore(1); int64_t t = esp_timer_get_time(); float d = float(t - t0);
		printf("### t=%ds cpu0=%.1f%% cpu1=%.1f%% ram=%u min=%u bloque=%u psram=%u pila_host=%u\n", int(t / 1000000), 100 - 100 * (i0 - idle0) / d, 100 - 100 * (i1 - idle1) / d,
			(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), s_host ? (unsigned)uxTaskGetStackHighWaterMark(s_host) : 0);
		g_cpu[0] = 100 - 100 * (i0 - idle0) / d; g_cpu[1] = 100 - 100 * (i1 - idle1) / d; idle0 = i0; idle1 = i1; t0 = t;
	}
}
