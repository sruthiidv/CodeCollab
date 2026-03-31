#ifndef COMMON_H
#define COMMON_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define MAX_USERNAME_LEN 64
#define MAX_DOC_NAME_LEN 128
#define MAX_TOKEN_LEN 97
#define MAX_MESSAGE_SIZE 1048576

int set_socket_options(int fd, int sndbuf, int rcvbuf, int enable_reuseaddr);
ssize_t recv_all(int fd, void *buf, size_t len);
ssize_t send_all(int fd, const void *buf, size_t len);
int random_bytes(uint8_t *buf, size_t len);
int random_hex(char *out, size_t out_len);
uint64_t now_unix(void);
void trim_newline(char *s);

#endif
