#pragma once
// MMDVMHost solo usa esto en modo demonio, que en el ESP32 no existe.
#include <sys/types.h>
struct passwd { uid_t pw_uid; gid_t pw_gid; };
#ifdef __cplusplus
extern "C" {
#endif
struct passwd* getpwnam(const char* name);
pid_t fork(void); pid_t setsid(void); int chdir(const char*); uid_t getuid(void); int setuid(uid_t); int setgid(gid_t);
#ifdef __cplusplus
}
#endif
