#ifndef LED_MAP_HTTP_SOCKETS_H
#define LED_MAP_HTTP_SOCKETS_H
#include <stddef.h>
#define SOL_SOCKET 1
#define SO_RCVTIMEO 2
typedef unsigned socklen_t;
struct timeval { long tv_sec; long tv_usec; };
int getsockopt(int, int, int, void *, socklen_t *);
int setsockopt(int, int, int, const void *, socklen_t);
#endif
