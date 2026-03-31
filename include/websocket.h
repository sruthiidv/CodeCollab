#ifndef WEBSOCKET_H
#define WEBSOCKET_H

#include <stddef.h>

int websocket_read_http_headers(int fd, char *buf, size_t cap, size_t *out_len);
int websocket_get_request_path(const char *headers, char *out_path, size_t path_cap);
int websocket_header_contains_token(const char *headers, const char *header_name, const char *token);
int websocket_server_handshake_from_headers(int fd, const char *headers, const char *expected_path);
int websocket_server_handshake(int fd);
int websocket_client_handshake(int fd, const char *host, const char *path);
int websocket_read_text_frame(int fd, char **out_payload, size_t *out_len);
int websocket_send_text_frame(int fd, const char *payload, size_t len, int mask);
int websocket_send_close(int fd);

#endif
