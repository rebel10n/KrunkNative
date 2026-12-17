#include <server.h>
#include <server_log.h>

#ifdef _WIN32
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#endif

void on_client_connect(ClientConnection *client) {
    char ip[INET_ADDRSTRLEN] = "0.0.0.0";
    inet_ntop(AF_INET, &client->addr.sin_addr, ip, sizeof(ip));
    server_log("%s connected from %s", client->name, ip);
}

void on_client_disconnect(ClientConnection *client) {
    server_log("%s disconnected", client->name[0] ? client->name : "client");
}

void on_client_event(ClientConnection *client) {

}
