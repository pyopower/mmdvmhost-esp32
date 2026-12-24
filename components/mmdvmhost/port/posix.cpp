#include <pwd.h>
#include <signal.h>
extern "C" {
__attribute__((weak)) _sig_func_ptr signal(int, _sig_func_ptr) { return nullptr; }
struct passwd* getpwnam(const char*) { return nullptr; }
__attribute__((weak)) pid_t fork(void) { return -1; }
__attribute__((weak)) pid_t setsid(void) { return -1; }
__attribute__((weak)) int chdir(const char*) { return -1; }
__attribute__((weak)) uid_t getuid(void) { return 1000; }
__attribute__((weak)) int setuid(uid_t) { return -1; }
__attribute__((weak)) int setgid(gid_t) { return -1; }
}
