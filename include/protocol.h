#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stddef.h>

typedef enum {
    CMD_UNKNOWN = 0,
    CMD_REGISTER,
    CMD_AUTH,
    CMD_OPEN,
    CMD_EDIT,
    CMD_PING
} command_type_t;

typedef struct {
    command_type_t type;
    char *arg1;
    char *arg2;
    int arg_int1;
    int arg_int2;
    char *payload;
    size_t payload_len;
} parsed_command_t;

int parse_command(const char *msg, size_t msg_len, parsed_command_t *out);
void free_parsed_command(parsed_command_t *cmd);

#endif
