#include "pal.h"

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>

int wasmine_pal_socket_init(void)
{
    WSADATA data;
    return WSAStartup(MAKEWORD(2, 2), &data) == 0 ? 0 : -1;
}

void wasmine_pal_socket_shutdown(void) { WSACleanup(); }

wasmine_socket wasmine_pal_listen(uint16_t port)
{
    SOCKET socket_handle;
    int reuse = 1;
    struct sockaddr_in address;
    socket_handle = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket_handle == INVALID_SOCKET) return WASMINE_SOCKET_INVALID;
    (void)setsockopt(socket_handle, SOL_SOCKET, SO_REUSEADDR,
                     (const char *)&reuse, sizeof(reuse));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port);
    if (bind(socket_handle, (struct sockaddr *)&address, sizeof(address)) == SOCKET_ERROR ||
        listen(socket_handle, 1) == SOCKET_ERROR) {
        closesocket(socket_handle);
        return WASMINE_SOCKET_INVALID;
    }
    return (wasmine_socket)(uintptr_t)socket_handle;
}

wasmine_socket wasmine_pal_accept(wasmine_socket listener)
{
    SOCKET socket_handle = accept((SOCKET)listener, NULL, NULL);
    return socket_handle == INVALID_SOCKET ? WASMINE_SOCKET_INVALID :
        (wasmine_socket)(uintptr_t)socket_handle;
}

int wasmine_pal_recv(wasmine_socket socket_handle, void *buffer, size_t size)
{
    return recv((SOCKET)socket_handle, (char *)buffer, (int)size, 0);
}

int wasmine_pal_send(wasmine_socket socket_handle, const void *buffer, size_t size)
{
    return send((SOCKET)socket_handle, (const char *)buffer, (int)size, 0);
}

void wasmine_pal_close(wasmine_socket socket_handle)
{
    closesocket((SOCKET)socket_handle);
}
