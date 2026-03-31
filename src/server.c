#include "common.h"
#include "db.h"
#include "protocol.h"
#include "websocket.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <sys/stat.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    char host[64];
    int port;
    char db_path[256];
    char web_root[256];
    int sndbuf;
    int rcvbuf;
    char bootstrap_user[64];
    char bootstrap_pass[128];
} server_config_t;

typedef struct client_conn {
    int fd;
    int authenticated;
    int user_id;
    char username[MAX_USERNAME_LEN];
    char session_token[MAX_TOKEN_LEN];
    int current_doc_id;
    int current_doc_version;
    char current_doc_name[MAX_DOC_NAME_LEN];
    pthread_mutex_t send_lock;
    struct client_conn *next;
} client_conn_t;

static server_config_t g_cfg;
static volatile sig_atomic_t g_running = 1;
static db_handle_t g_db;
static pthread_mutex_t g_db_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_clients_lock = PTHREAD_MUTEX_INITIALIZER;
static client_conn_t *g_clients = NULL;

static void on_sigint(int signo) {
    (void)signo;
    g_running = 0;
}

static int send_text_locked(client_conn_t *c, const char *msg, size_t len) {
    int rc;
    pthread_mutex_lock(&c->send_lock);
    rc = websocket_send_text_frame(c->fd, msg, len, 0);
    pthread_mutex_unlock(&c->send_lock);
    return rc;
}

static int send_text(client_conn_t *c, const char *msg) {
    return send_text_locked(c, msg, strlen(msg));
}

static int send_fmt(client_conn_t *c, const char *fmt, ...) {
    va_list ap;
    va_list ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        va_end(ap2);
        return -1;
    }

    char *buf = calloc((size_t)n + 1, 1);
    if (!buf) {
        va_end(ap2);
        return -1;
    }
    vsnprintf(buf, (size_t)n + 1, fmt, ap2);
    va_end(ap2);

    int rc = send_text_locked(c, buf, (size_t)n);
    free(buf);
    return rc;
}

static void add_client(client_conn_t *c) {
    pthread_mutex_lock(&g_clients_lock);
    c->next = g_clients;
    g_clients = c;
    pthread_mutex_unlock(&g_clients_lock);
}

static void remove_client(client_conn_t *c) {
    pthread_mutex_lock(&g_clients_lock);
    client_conn_t **pp = &g_clients;
    while (*pp) {
        if (*pp == c) {
            *pp = c->next;
            break;
        }
        pp = &((*pp)->next);
    }
    pthread_mutex_unlock(&g_clients_lock);
}

static void broadcast_update(client_conn_t *sender, int doc_id, int version, const char *content, size_t content_len) {
    int n = snprintf(NULL, 0, "UPDATE|%d|%d|%s|%zu|", doc_id, version, sender->username, content_len);
    if (n < 0) {
        return;
    }
    size_t header_len = (size_t)n;
    size_t total = header_len + content_len;
    char *msg = calloc(total + 1, 1);
    if (!msg) {
        return;
    }
    snprintf(msg, header_len + 1, "UPDATE|%d|%d|%s|%zu|", doc_id, version, sender->username, content_len);
    memcpy(msg + header_len, content, content_len);

    pthread_mutex_lock(&g_clients_lock);
    for (client_conn_t *it = g_clients; it; it = it->next) {
        if (it->authenticated && it->current_doc_id == doc_id) {
            it->current_doc_version = version;
            send_text_locked(it, msg, total);
        }
    }
    pthread_mutex_unlock(&g_clients_lock);
    free(msg);
}

static void usage(const char *prog) {
    fprintf(stderr,
            "Usage: %s [--host IP] [--port N] [--db PATH] [--web-root PATH] [--sndbuf BYTES] [--rcvbuf BYTES] "
            "[--bootstrap-user U --bootstrap-pass P]\n",
            prog);
}

static int parse_args(int argc, char **argv, server_config_t *cfg) {
    strncpy(cfg->host, "0.0.0.0", sizeof(cfg->host) - 1);
    cfg->port = 8080;
    strncpy(cfg->db_path, "collab.db", sizeof(cfg->db_path) - 1);
    strncpy(cfg->web_root, "public", sizeof(cfg->web_root) - 1);
    cfg->sndbuf = 65536;
    cfg->rcvbuf = 65536;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
            strncpy(cfg->host, argv[++i], sizeof(cfg->host) - 1);
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            cfg->port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--db") == 0 && i + 1 < argc) {
            strncpy(cfg->db_path, argv[++i], sizeof(cfg->db_path) - 1);
        } else if (strcmp(argv[i], "--web-root") == 0 && i + 1 < argc) {
            strncpy(cfg->web_root, argv[++i], sizeof(cfg->web_root) - 1);
        } else if (strcmp(argv[i], "--sndbuf") == 0 && i + 1 < argc) {
            cfg->sndbuf = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--rcvbuf") == 0 && i + 1 < argc) {
            cfg->rcvbuf = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--bootstrap-user") == 0 && i + 1 < argc) {
            strncpy(cfg->bootstrap_user, argv[++i], sizeof(cfg->bootstrap_user) - 1);
        } else if (strcmp(argv[i], "--bootstrap-pass") == 0 && i + 1 < argc) {
            strncpy(cfg->bootstrap_pass, argv[++i], sizeof(cfg->bootstrap_pass) - 1);
        } else {
            usage(argv[0]);
            return -1;
        }
    }

    if (cfg->port <= 0 || cfg->port > 65535) {
        return -1;
    }
    return 0;
}

static const char *content_type_for_path(const char *path) {
    const char *dot = strrchr(path, '.');
    if (!dot) {
        return "application/octet-stream";
    }
    if (strcmp(dot, ".html") == 0) {
        return "text/html; charset=utf-8";
    }
    if (strcmp(dot, ".css") == 0) {
        return "text/css; charset=utf-8";
    }
    if (strcmp(dot, ".js") == 0) {
        return "application/javascript; charset=utf-8";
    }
    if (strcmp(dot, ".json") == 0) {
        return "application/json; charset=utf-8";
    }
    return "application/octet-stream";
}

static int send_http_response(int fd,
                              int status,
                              const char *status_text,
                              const char *content_type,
                              const void *body,
                              size_t body_len) {
    char hdr[1024];
    int n = snprintf(hdr, sizeof(hdr),
                     "HTTP/1.1 %d %s\r\n"
                     "Content-Type: %s\r\n"
                     "Content-Length: %zu\r\n"
                     "Connection: close\r\n\r\n",
                     status,
                     status_text,
                     content_type,
                     body_len);
    if (n <= 0 || n >= (int)sizeof(hdr)) {
        return -1;
    }
    if (send_all(fd, hdr, (size_t)n) <= 0) {
        return -1;
    }
    if (body_len > 0 && body) {
        if (send_all(fd, body, body_len) <= 0) {
            return -1;
        }
    }
    return 0;
}

static int sanitize_path(const char *raw_path, char *out, size_t out_cap) {
    char tmp[256];
    const char *path = raw_path;
    const char *q = strchr(raw_path, '?');
    size_t len = q ? (size_t)(q - raw_path) : strlen(raw_path);

    if (len == 0 || len >= sizeof(tmp)) {
        return -1;
    }

    memcpy(tmp, path, len);
    tmp[len] = '\0';

    if (strcmp(tmp, "/") == 0) {
        if (snprintf(out, out_cap, "index.html") >= (int)out_cap) {
            return -1;
        }
        return 0;
    }

    if (tmp[0] != '/') {
        return -1;
    }
    if (strstr(tmp, "..") != NULL) {
        return -1;
    }

    if (snprintf(out, out_cap, "%s", tmp + 1) >= (int)out_cap) {
        return -1;
    }
    return 0;
}

static int serve_static_file(int fd, const char *request_path) {
    char rel[256];
    char full[512];
    struct stat st;
    FILE *f;
    void *buf;

    if (sanitize_path(request_path, rel, sizeof(rel)) != 0) {
        const char *body = "Bad Request\n";
        return send_http_response(fd, 400, "Bad Request", "text/plain; charset=utf-8", body, strlen(body));
    }

    if (snprintf(full, sizeof(full), "%s/%s", g_cfg.web_root, rel) >= (int)sizeof(full)) {
        const char *body = "Path Too Long\n";
        return send_http_response(fd, 414, "URI Too Long", "text/plain; charset=utf-8", body, strlen(body));
    }

    if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) {
        const char *body = "Not Found\n";
        return send_http_response(fd, 404, "Not Found", "text/plain; charset=utf-8", body, strlen(body));
    }

    f = fopen(full, "rb");
    if (!f) {
        const char *body = "Internal Server Error\n";
        return send_http_response(fd, 500, "Internal Server Error", "text/plain; charset=utf-8", body, strlen(body));
    }

    buf = calloc((size_t)st.st_size + 1, 1);
    if (!buf) {
        fclose(f);
        const char *body = "Internal Server Error\n";
        return send_http_response(fd, 500, "Internal Server Error", "text/plain; charset=utf-8", body, strlen(body));
    }

    if (fread(buf, 1, (size_t)st.st_size, f) != (size_t)st.st_size) {
        fclose(f);
        free(buf);
        const char *body = "Internal Server Error\n";
        return send_http_response(fd, 500, "Internal Server Error", "text/plain; charset=utf-8", body, strlen(body));
    }
    fclose(f);

    int rc = send_http_response(fd,
                                200,
                                "OK",
                                content_type_for_path(rel),
                                buf,
                                (size_t)st.st_size);
    free(buf);
    return rc;
}

static int active_client_count(void) {
    int count = 0;
    pthread_mutex_lock(&g_clients_lock);
    for (client_conn_t *it = g_clients; it; it = it->next) {
        if (it->authenticated) {
            count++;
        }
    }
    pthread_mutex_unlock(&g_clients_lock);
    return count;
}

static int handle_command(client_conn_t *c, const char *msg, size_t msg_len) {
    parsed_command_t cmd;
    if (parse_command(msg, msg_len, &cmd) != 0) {
        send_text(c, "ERR|BAD_COMMAND");
        return 0;
    }

    if (cmd.type == CMD_PING) {
        send_text(c, "PONG");
        free_parsed_command(&cmd);
        return 0;
    }

    if (cmd.type == CMD_REGISTER) {
        if (!cmd.arg1 || !cmd.arg2 || strlen(cmd.arg1) == 0 || strlen(cmd.arg2) == 0) {
            send_text(c, "ERR|INVALID_CREDENTIALS");
            free_parsed_command(&cmd);
            return 0;
        }

        pthread_mutex_lock(&g_db_lock);
        int rc = db_register_user(&g_db, cmd.arg1, cmd.arg2);
        pthread_mutex_unlock(&g_db_lock);
        if (rc == 0) {
            send_text(c, "OK|REGISTER");
        } else if (rc == -2) {
            send_text(c, "ERR|USER_ALREADY_EXISTS");
        } else {
            send_text(c, "ERR|REGISTER_FAILED");
        }
        free_parsed_command(&cmd);
        return 0;
    }

    if (cmd.type == CMD_AUTH) {
        int user_id = 0;
        char token[MAX_TOKEN_LEN];

        pthread_mutex_lock(&g_db_lock);
        int rc = db_authenticate_user(&g_db, cmd.arg1, cmd.arg2, &user_id);
        if (rc == 0) {
            if (random_hex(token, sizeof(token)) != 0) {
                rc = -1;
            } else {
                rc = db_create_session(&g_db, user_id, token);
            }
        }
        pthread_mutex_unlock(&g_db_lock);

        if (rc != 0) {
            if (rc == -2) {
                send_text(c, "ERR|USER_NOT_FOUND");
            } else if (rc == -3) {
                send_text(c, "ERR|INVALID_CREDENTIALS");
            } else {
                send_text(c, "ERR|AUTH_FAILED");
            }
            free_parsed_command(&cmd);
            return 0;
        }

        c->authenticated = 1;
        c->user_id = user_id;
        strncpy(c->username, cmd.arg1, sizeof(c->username) - 1);
        snprintf(c->session_token, sizeof(c->session_token), "%s", token);
        send_fmt(c, "OK|AUTH|%s|%d|%d", token, user_id, active_client_count());
        free_parsed_command(&cmd);
        return 0;
    }

    if (!c->authenticated) {
        send_text(c, "ERR|NOT_AUTHENTICATED");
        free_parsed_command(&cmd);
        return 0;
    }

    if (cmd.type == CMD_OPEN) {
        int doc_id = 0;
        int version = 0;
        char *content = NULL;

        pthread_mutex_lock(&g_db_lock);
        int rc = db_get_or_create_document(&g_db, cmd.arg1, &doc_id, &content, &version);
        db_touch_session(&g_db, c->session_token);
        pthread_mutex_unlock(&g_db_lock);

        if (rc != 0) {
            send_text(c, "ERR|OPEN_FAILED");
            free(content);
            free_parsed_command(&cmd);
            return 0;
        }

        c->current_doc_id = doc_id;
        c->current_doc_version = version;
        strncpy(c->current_doc_name, cmd.arg1, sizeof(c->current_doc_name) - 1);

        send_fmt(c, "DOC|%d|%d|%zu|%s", doc_id, version, strlen(content), content);
        free(content);
        free_parsed_command(&cmd);
        return 0;
    }

    if (cmd.type == CMD_EDIT) {
        if (c->current_doc_id <= 0) {
            send_text(c, "ERR|NO_DOCUMENT_OPEN");
            free_parsed_command(&cmd);
            return 0;
        }
        if (cmd.arg_int1 != c->current_doc_id) {
            send_text(c, "ERR|DOCUMENT_MISMATCH");
            free_parsed_command(&cmd);
            return 0;
        }

        int new_version = 0;
        pthread_mutex_lock(&g_db_lock);
        int rc = db_apply_edit(&g_db, c->current_doc_id, c->user_id, cmd.payload, cmd.arg_int2, &new_version);
        db_touch_session(&g_db, c->session_token);

        if (rc == -2) {
            char *name = NULL;
            char *content = NULL;
            int version = 0;
            int load_rc = db_get_document_by_id(&g_db, c->current_doc_id, &name, &content, &version);
            pthread_mutex_unlock(&g_db_lock);
            if (load_rc == 0) {
                c->current_doc_version = version;
                send_fmt(c, "ERR|VERSION_CONFLICT|%d|%d|%zu|%s", c->current_doc_id, version, strlen(content), content);
            } else {
                send_text(c, "ERR|VERSION_CONFLICT");
            }
            free(name);
            free(content);
            free_parsed_command(&cmd);
            return 0;
        }
        pthread_mutex_unlock(&g_db_lock);

        if (rc != 0) {
            send_text(c, "ERR|EDIT_FAILED");
            free_parsed_command(&cmd);
            return 0;
        }

        c->current_doc_version = new_version;
        send_fmt(c, "OK|EDIT|%d", new_version);
        broadcast_update(c, c->current_doc_id, new_version, cmd.payload, cmd.payload_len);

        free_parsed_command(&cmd);
        return 0;
    }

    send_text(c, "ERR|UNSUPPORTED_COMMAND");
    free_parsed_command(&cmd);
    return 0;
}

static void *client_thread(void *arg) {
    client_conn_t *c = (client_conn_t *)arg;
    int ws_mode = 0;
    char headers[8192];
    size_t headers_len = 0;
    char path[256];

    if (set_socket_options(c->fd, g_cfg.sndbuf, g_cfg.rcvbuf, 0) != 0) {
        goto cleanup;
    }

    if (websocket_read_http_headers(c->fd, headers, sizeof(headers), &headers_len) != 0) {
        goto cleanup;
    }
    (void)headers_len;

    if (websocket_get_request_path(headers, path, sizeof(path)) != 0) {
        const char *body = "Bad Request\n";
        send_http_response(c->fd, 400, "Bad Request", "text/plain; charset=utf-8", body, strlen(body));
        goto cleanup;
    }

    if (websocket_header_contains_token(headers, "Upgrade:", "websocket")) {
        if (websocket_server_handshake_from_headers(c->fd, headers, "/ws") != 0) {
            const char *body = "WebSocket Upgrade Failed\n";
            send_http_response(c->fd, 400, "Bad Request", "text/plain; charset=utf-8", body, strlen(body));
            goto cleanup;
        }
        ws_mode = 1;
    } else {
        serve_static_file(c->fd, path);
        goto cleanup;
    }

    send_text(c, "OK|CONNECTED");

    while (g_running) {
        char *payload = NULL;
        size_t payload_len = 0;
        int rc = websocket_read_text_frame(c->fd, &payload, &payload_len);
        if (rc == 1) {
            free(payload);
            break;
        }
        if (rc != 0) {
            free(payload);
            break;
        }

        if (handle_command(c, payload, payload_len) != 0) {
            free(payload);
            break;
        }

        free(payload);
    }

cleanup:
    if (c->session_token[0] != '\0') {
        pthread_mutex_lock(&g_db_lock);
        db_close_session(&g_db, c->session_token);
        pthread_mutex_unlock(&g_db_lock);
    }

    remove_client(c);
    if (ws_mode) {
        websocket_send_close(c->fd);
    }
    close(c->fd);
    pthread_mutex_destroy(&c->send_lock);
    free(c);
    return NULL;
}

int main(int argc, char **argv) {
    if (parse_args(argc, argv, &g_cfg) != 0) {
        return 1;
    }

    signal(SIGINT, on_sigint);
    signal(SIGTERM, on_sigint);

    if (db_open(&g_db, g_cfg.db_path) != 0) {
        fprintf(stderr, "failed to open db: %s\n", g_cfg.db_path);
        return 1;
    }
    if (db_init_schema(&g_db) != 0) {
        fprintf(stderr, "failed to init db schema\n");
        db_close(&g_db);
        return 1;
    }

    if (strlen(g_cfg.bootstrap_user) > 0 && strlen(g_cfg.bootstrap_pass) > 0) {
        pthread_mutex_lock(&g_db_lock);
        db_register_user(&g_db, g_cfg.bootstrap_user, g_cfg.bootstrap_pass);
        pthread_mutex_unlock(&g_db_lock);
    }

    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        perror("socket");
        db_close(&g_db);
        return 1;
    }

    if (set_socket_options(listen_fd, g_cfg.sndbuf, g_cfg.rcvbuf, 1) != 0) {
        perror("setsockopt");
        close(listen_fd);
        db_close(&g_db);
        return 1;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)g_cfg.port);
    if (inet_pton(AF_INET, g_cfg.host, &addr.sin_addr) != 1) {
        fprintf(stderr, "invalid host: %s\n", g_cfg.host);
        close(listen_fd);
        db_close(&g_db);
        return 1;
    }

    if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        perror("bind");
        close(listen_fd);
        db_close(&g_db);
        return 1;
    }

    if (listen(listen_fd, 64) != 0) {
        perror("listen");
        close(listen_fd);
        db_close(&g_db);
        return 1;
    }

    printf("Server listening on %s:%d\n", g_cfg.host, g_cfg.port);

    while (g_running) {
        struct sockaddr_in peer;
        socklen_t peer_len = sizeof(peer);
        int fd = accept(listen_fd, (struct sockaddr *)&peer, &peer_len);
        if (fd < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("accept");
            break;
        }

        client_conn_t *c = calloc(1, sizeof(*c));
        if (!c) {
            close(fd);
            continue;
        }
        c->fd = fd;
        pthread_mutex_init(&c->send_lock, NULL);
        add_client(c);

        pthread_t tid;
        if (pthread_create(&tid, NULL, client_thread, c) != 0) {
            remove_client(c);
            pthread_mutex_destroy(&c->send_lock);
            close(fd);
            free(c);
            continue;
        }
        pthread_detach(tid);
    }

    close(listen_fd);
    db_close(&g_db);
    return 0;
}
