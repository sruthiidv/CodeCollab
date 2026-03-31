#include "common.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/tcp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

int set_socket_options(int fd, int sndbuf, int rcvbuf, int enable_reuseaddr) {
    int yes = 1;
    if (enable_reuseaddr) {
        if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) < 0) {
            return -1;
        }
    }
    if (setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &yes, sizeof(yes)) < 0) {
        return -1;
    }
    if (sndbuf > 0) {
        if (setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf)) < 0) {
            return -1;
        }
    }
    if (rcvbuf > 0) {
        if (setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf)) < 0) {
            return -1;
        }
    }
    if (setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes)) < 0) {
        return -1;
    }
    return 0;
}

ssize_t recv_all(int fd, void *buf, size_t len) {
    size_t total = 0;
    char *p = (char *)buf;
    while (total < len) {
        ssize_t n = recv(fd, p + total, len - total, 0);
        if (n == 0) {
            return 0;
        }
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        total += (size_t)n;
    }
    return (ssize_t)total;
}

ssize_t send_all(int fd, const void *buf, size_t len) {
    size_t total = 0;
    const char *p = (const char *)buf;
    while (total < len) {
        ssize_t n = send(fd, p + total, len - total, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        total += (size_t)n;
    }
    return (ssize_t)total;
}

int random_bytes(uint8_t *buf, size_t len) {
    FILE *f = fopen("/dev/urandom", "rb");
    if (f) {
        size_t n = fread(buf, 1, len, f);
        fclose(f);
        if (n == len) {
            return 0;
        }
    }

    srand((unsigned int)(time(NULL) ^ getpid()));
    for (size_t i = 0; i < len; i++) {
        buf[i] = (uint8_t)(rand() & 0xFF);
    }
    return 0;
}

int random_hex(char *out, size_t out_len) {
    if (out_len < 3 || ((out_len - 1) % 2 != 0)) {
        return -1;
    }
    size_t bytes_len = (out_len - 1) / 2;
    uint8_t *tmp = calloc(bytes_len, 1);
    if (!tmp) {
        return -1;
    }
    if (random_bytes(tmp, bytes_len) != 0) {
        free(tmp);
        return -1;
    }
    for (size_t i = 0; i < bytes_len; i++) {
        snprintf(out + i * 2, 3, "%02x", tmp[i]);
    }
    out[out_len - 1] = '\0';
    free(tmp);
    return 0;
}

uint64_t now_unix(void) {
    return (uint64_t)time(NULL);
}

void trim_newline(char *s) {
    if (!s) {
        return;
    }
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r')) {
        s[n - 1] = '\0';
        n--;
    }
}
