#ifndef TEST_PROV_SOCKETS_H
#define TEST_PROV_SOCKETS_H
#include <sys/time.h>
#include <sys/socket.h>
#include <unistd.h>
/* Never bind a host port. A failed listener keeps the real portal loop pending. */
static inline int lwip_socket(int family, int type, int protocol)
{
    (void)family; (void)type; (void)protocol;
    return -1;
}
#define lwip_setsockopt setsockopt
#define lwip_bind bind
#define lwip_listen listen
#define lwip_accept accept
#define lwip_recv recv
#define lwip_recvfrom recvfrom
#define lwip_send send
#define lwip_sendto sendto
#define lwip_close close
#endif
