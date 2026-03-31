#include "protocol.h"

#include <stdlib.h>
#include <string.h>

static char *dup_range(const char *src, size_t n) {
    char *out = calloc(n + 1, 1);
    if (!out) {
        return NULL;
    }
    memcpy(out, src, n);
    out[n] = '\0';
    return out;
}

static int parse_edit(const char *msg, size_t msg_len, parsed_command_t *out) {
    const char *p = msg;
    const char *end = msg + msg_len;

    const char *d1 = memchr(p, '|', (size_t)(end - p));
    if (!d1) {
        return -1;
    }
    const char *d2 = memchr(d1 + 1, '|', (size_t)(end - (d1 + 1)));
    if (!d2) {
        return -1;
    }
    const char *d3 = memchr(d2 + 1, '|', (size_t)(end - (d2 + 1)));
    if (!d3) {
        return -1;
    }

    out->arg_int1 = atoi(d1 + 1);
    out->arg_int2 = atoi(d2 + 1);
    int payload_len = atoi(d3 + 1);
    if (payload_len < 0) {
        return -1;
    }

    const char *payload = memchr(d3 + 1, '|', (size_t)(end - (d3 + 1)));
    if (!payload) {
        return -1;
    }
    payload++;

    size_t remain = (size_t)(end - payload);
    if ((size_t)payload_len != remain) {
        return -1;
    }

    out->payload = dup_range(payload, remain);
    out->payload_len = remain;
    return out->payload ? 0 : -1;
}

int parse_command(const char *msg, size_t msg_len, parsed_command_t *out) {
    memset(out, 0, sizeof(*out));
    if (!msg || msg_len == 0) {
        return -1;
    }

    if (msg_len >= 9 && strncmp(msg, "REGISTER|", 9) == 0) {
        const char *sep = memchr(msg + 9, '|', msg_len - 9);
        if (!sep) {
            return -1;
        }
        out->type = CMD_REGISTER;
        out->arg1 = dup_range(msg + 9, (size_t)(sep - (msg + 9)));
        out->arg2 = dup_range(sep + 1, (size_t)((msg + msg_len) - (sep + 1)));
        return (out->arg1 && out->arg2) ? 0 : -1;
    }

    if (msg_len >= 5 && strncmp(msg, "AUTH|", 5) == 0) {
        const char *sep = memchr(msg + 5, '|', msg_len - 5);
        if (!sep) {
            return -1;
        }
        out->type = CMD_AUTH;
        out->arg1 = dup_range(msg + 5, (size_t)(sep - (msg + 5)));
        out->arg2 = dup_range(sep + 1, (size_t)((msg + msg_len) - (sep + 1)));
        return (out->arg1 && out->arg2) ? 0 : -1;
    }

    if (msg_len >= 5 && strncmp(msg, "OPEN|", 5) == 0) {
        out->type = CMD_OPEN;
        out->arg1 = dup_range(msg + 5, msg_len - 5);
        return out->arg1 ? 0 : -1;
    }

    if (msg_len >= 5 && strncmp(msg, "EDIT|", 5) == 0) {
        out->type = CMD_EDIT;
        return parse_edit(msg, msg_len, out);
    }

    if (msg_len == 4 && strncmp(msg, "PING", 4) == 0) {
        out->type = CMD_PING;
        return 0;
    }

    return -1;
}

void free_parsed_command(parsed_command_t *cmd) {
    if (!cmd) {
        return;
    }
    free(cmd->arg1);
    free(cmd->arg2);
    free(cmd->payload);
    memset(cmd, 0, sizeof(*cmd));
}
