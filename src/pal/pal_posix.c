#include "pal.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

int wasmine_pal_socket_init(void) { return 0; }
void wasmine_pal_socket_shutdown(void) { }

wasmine_socket wasmine_pal_listen(uint16_t port)
{
    int socket_fd;
    int reuse = 1;
    struct sockaddr_in address;
    socket_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (socket_fd < 0) return WASMINE_SOCKET_INVALID;
    (void)setsockopt(socket_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port);
    if (bind(socket_fd, (struct sockaddr *)&address, sizeof(address)) != 0 ||
        listen(socket_fd, 1) != 0) {
        close(socket_fd);
        return WASMINE_SOCKET_INVALID;
    }
    return (wasmine_socket)(uintptr_t)socket_fd;
}

wasmine_socket wasmine_pal_accept(wasmine_socket listener)
{
    int socket_fd = accept((int)listener, NULL, NULL);
    return socket_fd < 0 ? WASMINE_SOCKET_INVALID :
        (wasmine_socket)(uintptr_t)socket_fd;
}

int wasmine_pal_recv(wasmine_socket socket_handle, void *buffer, size_t size)
{
    return (int)recv((int)socket_handle, buffer, size, 0);
}

int wasmine_pal_send(wasmine_socket socket_handle, const void *buffer, size_t size)
{
    return (int)send((int)socket_handle, buffer, size, 0);
}

void wasmine_pal_close(wasmine_socket socket_handle)
{
    close((int)socket_handle);
}
