#include "Thread.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
CThread::CThread() : m_thread() {}
CThread::~CThread() {}
bool CThread::run() {
	pthread_attr_t a; ::pthread_attr_init(&a); ::pthread_attr_setstacksize(&a, 6144);
	bool ok = ::pthread_create(&m_thread, &a, helper, this) == 0;
	::pthread_attr_destroy(&a); return ok;
}
void CThread::wait() { ::pthread_join(m_thread, nullptr); }
void* CThread::helper(void* arg) { ((CThread*)arg)->entry(); return nullptr; }
void CThread::sleep(unsigned int ms) { vTaskDelay(ms ? pdMS_TO_TICKS(ms) : 1); }
