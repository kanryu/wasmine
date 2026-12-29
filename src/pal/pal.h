#ifndef WASMINE_PAL_H
#define WASMINE_PAL_H

#include <stddef.h>
#include <stdint.h>

typedef uintptr_t wasmine_socket;

#define WASMINE_SOCKET_INVALID ((wasmine_socket)(uintptr_t)-1)

int wasmine_pal_socket_init(void);
void wasmine_pal_socket_shutdown(void);
wasmine_socket wasmine_pal_listen(uint16_t port);
wasmine_socket wasmine_pal_accept(wasmine_socket listener);
int wasmine_pal_recv(wasmine_socket socket, void *buffer, size_t size);
int wasmine_pal_send(wasmine_socket socket, const void *buffer, size_t size);
void wasmine_pal_close(wasmine_socket socket);

#endif /* WASMINE_PAL_H */
