#pragma once
#include <sys/poll.h>
#include <string.h>
// lwip no la trae
#ifndef IN6_ARE_ADDR_EQUAL
#define IN6_ARE_ADDR_EQUAL(a, b) (::memcmp((a), (b), sizeof(struct in6_addr)) == 0)
#endif
