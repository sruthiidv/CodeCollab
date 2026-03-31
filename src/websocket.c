#include "websocket.h"
#include "common.h"

#include <arpa/inet.h>
#include <openssl/evp.h>
#include <openssl/sha.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WS_GUID "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"

static uint64_t host_to_be64(uint64_t x) {
    uint32_t hi = (uint32_t)(x >> 32);
    uint32_t lo = (uint32_t)(x & 0xFFFFFFFFu);
    uint64_t nhi = (uint64_t)htonl(hi);
    uint64_t nlo = (uint64_t)htonl(lo);
    return (nlo << 32) | nhi;
}

static uint64_t be64_to_host(uint64_t x) {
    uint32_t hi = (uint32_t)(x >> 32);
    uint32_t lo = (uint32_t)(x & 0xFFFFFFFFu);
    uint64_t hhi = (uint64_t)ntohl(hi);
    uint64_t hlo = (uint64_t)ntohl(lo);
    return (hlo << 32) | hhi;
}

int websocket_read_http_headers(int fd, char *buf, size_t cap, size_t *out_len) {
    size_t n = 0;
    while (n + 1 < cap) {
        ssize_t r = recv(fd, buf + n, 1, 0);
        if (r <= 0) {
            return -1;
        }
        n += (size_t)r;
        if (n >= 4 && memcmp(buf + n - 4, "\r\n\r\n", 4) == 0) {
            buf[n] = '\0';
            *out_len = n;
            return 0;
        }
    }
    return -1;
}

static int extract_header(const char *headers, const char *name, char *out, size_t cap) {
    const char *p = headers;
    size_t name_len = strlen(name);
    while ((p = strstr(p, name)) != NULL) {
        if ((p == headers || p[-1] == '\n') && strncmp(p, name, name_len) == 0) {
            p += name_len;
            while (*p == ' ') {
                p++;
            }
            const char *e = strstr(p, "\r\n");
            if (!e) {
                return -1;
            }
            size_t len = (size_t)(e - p);
            if (len + 1 > cap) {
                return -1;
            }
            memcpy(out, p, len);
            out[len] = '\0';
            return 0;
        }
        p += name_len;
    }
    return -1;
}

int websocket_get_request_path(const char *headers, char *out_path, size_t path_cap) {
    const char *s = headers;
    const char *sp1;
    const char *sp2;
    size_t len;

    if (strncmp(s, "GET ", 4) != 0) {
        return -1;
    }
    sp1 = strchr(s, ' ');
    if (!sp1) {
        return -1;
    }
    sp1++;
    sp2 = strchr(sp1, ' ');
    if (!sp2) {
        return -1;
    }
    len = (size_t)(sp2 - sp1);
    if (len == 0 || len + 1 > path_cap) {
        return -1;
    }
    memcpy(out_path, sp1, len);
    out_path[len] = '\0';
    return 0;
}

int websocket_header_contains_token(const char *headers, const char *header_name, const char *token) {
    char value[512];
    if (extract_header(headers, header_name, value, sizeof(value)) != 0) {
        return 0;
    }
    return strstr(value, token) != NULL;
}

static int build_accept_key(const char *client_key, char *out, size_t out_cap) {
    char tmp[256];
    unsigned char sha[SHA_DIGEST_LENGTH];

    if (snprintf(tmp, sizeof(tmp), "%s%s", client_key, WS_GUID) >= (int)sizeof(tmp)) {
        return -1;
    }

    SHA1((const unsigned char *)tmp, strlen(tmp), sha);
    int written = EVP_EncodeBlock((unsigned char *)out, sha, SHA_DIGEST_LENGTH);
    if (written <= 0 || (size_t)written + 1 > out_cap) {
        return -1;
    }
    out[written] = '\0';
    return 0;
}

int websocket_server_handshake_from_headers(int fd, const char *headers, const char *expected_path) {
    char path[256];
    char sec_key[256];
    char accept_key[256];
    char resp[1024];

    if (strncmp(headers, "GET ", 4) != 0) {
        return -1;
    }

    if (expected_path && websocket_get_request_path(headers, path, sizeof(path)) != 0) {
        return -1;
    }
    if (expected_path && strcmp(path, expected_path) != 0) {
        return -1;
    }

    if (!websocket_header_contains_token(headers, "Upgrade:", "websocket")) {
        return -1;
    }
    if (!websocket_header_contains_token(headers, "Connection:", "Upgrade") &&
        !websocket_header_contains_token(headers, "Connection:", "upgrade")) {
        return -1;
    }

    if (extract_header(headers, "Sec-WebSocket-Key:", sec_key, sizeof(sec_key)) != 0) {
        return -1;
    }

    if (build_accept_key(sec_key, accept_key, sizeof(accept_key)) != 0) {
        return -1;
    }

    int len = snprintf(resp, sizeof(resp),
                       "HTTP/1.1 101 Switching Protocols\r\n"
                       "Upgrade: websocket\r\n"
                       "Connection: Upgrade\r\n"
                       "Sec-WebSocket-Accept: %s\r\n\r\n",
                       accept_key);
    if (len <= 0 || len >= (int)sizeof(resp)) {
        return -1;
    }

    return send_all(fd, resp, (size_t)len) > 0 ? 0 : -1;
}

int websocket_server_handshake(int fd) {
    char headers[8192];
    size_t n = 0;

    if (websocket_read_http_headers(fd, headers, sizeof(headers), &n) != 0) {
        return -1;
    }
    (void)n;
    return websocket_server_handshake_from_headers(fd, headers, NULL);
}

int websocket_client_handshake(int fd, const char *host, const char *path) {
    uint8_t key_raw[16];
    char key_b64[64];
    char req[1024];
    char resp[4096];
    size_t rlen = 0;

    if (random_bytes(key_raw, sizeof(key_raw)) != 0) {
        return -1;
    }

    int k = EVP_EncodeBlock((unsigned char *)key_b64, key_raw, (int)sizeof(key_raw));
    if (k <= 0) {
        return -1;
    }
    key_b64[k] = '\0';

    int req_len = snprintf(req, sizeof(req),
                           "GET %s HTTP/1.1\r\n"
                           "Host: %s\r\n"
                           "Upgrade: websocket\r\n"
                           "Connection: Upgrade\r\n"
                           "Sec-WebSocket-Key: %s\r\n"
                           "Sec-WebSocket-Version: 13\r\n\r\n",
                           path, host, key_b64);
    if (req_len <= 0 || req_len >= (int)sizeof(req)) {
        return -1;
    }

    if (send_all(fd, req, (size_t)req_len) <= 0) {
        return -1;
    }

    if (websocket_read_http_headers(fd, resp, sizeof(resp), &rlen) != 0) {
        return -1;
    }
    (void)rlen;

    if (strncmp(resp, "HTTP/1.1 101", 12) != 0) {
        return -1;
    }
    return 0;
}

int websocket_read_text_frame(int fd, char **out_payload, size_t *out_len) {
    uint8_t hdr[2];
    uint8_t mask[4];
    uint64_t payload_len = 0;
    int masked;

    *out_payload = NULL;
    *out_len = 0;

    if (recv_all(fd, hdr, 2) <= 0) {
        return -1;
    }

    uint8_t opcode = (uint8_t)(hdr[0] & 0x0F);
    masked = (hdr[1] & 0x80) != 0;
    payload_len = (uint64_t)(hdr[1] & 0x7F);

    if (opcode == 0x8) {
        return 1;
    }
    if (opcode != 0x1) {
        return -1;
    }

    if (payload_len == 126) {
        uint16_t n16;
        if (recv_all(fd, &n16, 2) <= 0) {
            return -1;
        }
        payload_len = ntohs(n16);
    } else if (payload_len == 127) {
        uint64_t n64;
        if (recv_all(fd, &n64, 8) <= 0) {
            return -1;
        }
        payload_len = be64_to_host(n64);
    }

    if (payload_len > MAX_MESSAGE_SIZE) {
        return -1;
    }

    if (masked) {
        if (recv_all(fd, mask, 4) <= 0) {
            return -1;
        }
    }

    char *payload = calloc((size_t)payload_len + 1, 1);
    if (!payload) {
        return -1;
    }
    if (payload_len > 0) {
        if (recv_all(fd, payload, (size_t)payload_len) <= 0) {
            free(payload);
            return -1;
        }
    }

    if (masked) {
        for (uint64_t i = 0; i < payload_len; i++) {
            payload[i] = (char)(payload[i] ^ mask[i % 4]);
        }
    }
    payload[payload_len] = '\0';

    *out_payload = payload;
    *out_len = (size_t)payload_len;
    return 0;
}

int websocket_send_text_frame(int fd, const char *payload, size_t len, int mask) {
    uint8_t hdr[14];
    size_t hdr_len = 0;
    uint8_t mask_key[4] = {0};

    if (len > MAX_MESSAGE_SIZE) {
        return -1;
    }

    hdr[0] = 0x81;
    hdr_len = 1;

    if (len < 126) {
        hdr[1] = (uint8_t)len;
        hdr_len = 2;
    } else if (len <= 0xFFFF) {
        hdr[1] = 126;
        uint16_t n16 = htons((uint16_t)len);
        memcpy(hdr + 2, &n16, 2);
        hdr_len = 4;
    } else {
        hdr[1] = 127;
        uint64_t n64 = host_to_be64((uint64_t)len);
        memcpy(hdr + 2, &n64, 8);
        hdr_len = 10;
    }

    if (mask) {
        hdr[1] |= 0x80;
        if (random_bytes(mask_key, sizeof(mask_key)) != 0) {
            return -1;
        }
        memcpy(hdr + hdr_len, mask_key, 4);
        hdr_len += 4;
    }

    if (send_all(fd, hdr, hdr_len) <= 0) {
        return -1;
    }

    if (len == 0) {
        return 0;
    }

    if (mask) {
        char *tmp = calloc(len, 1);
        if (!tmp) {
            return -1;
        }
        for (size_t i = 0; i < len; i++) {
            tmp[i] = (char)(payload[i] ^ mask_key[i % 4]);
        }
        int ok = send_all(fd, tmp, len) > 0 ? 0 : -1;
        free(tmp);
        return ok;
    }

    return send_all(fd, payload, len) > 0 ? 0 : -1;
}

int websocket_send_close(int fd) {
    uint8_t frame[2] = {0x88, 0x00};
    return send_all(fd, frame, sizeof(frame)) > 0 ? 0 : -1;
}
