#ifndef DB_H
#define DB_H

#include <sqlite3.h>

typedef struct {
    sqlite3 *conn;
} db_handle_t;

int db_open(db_handle_t *db, const char *path);
void db_close(db_handle_t *db);
int db_init_schema(db_handle_t *db);

int db_register_user(db_handle_t *db, const char *username, const char *password);
int db_authenticate_user(db_handle_t *db, const char *username, const char *password, int *out_user_id);

int db_create_session(db_handle_t *db, int user_id, const char *token);
int db_touch_session(db_handle_t *db, const char *token);
int db_close_session(db_handle_t *db, const char *token);

int db_get_or_create_document(db_handle_t *db, const char *name, int *out_doc_id, char **out_content, int *out_version);
int db_get_document_by_id(db_handle_t *db, int doc_id, char **out_name, char **out_content, int *out_version);
int db_apply_edit(db_handle_t *db, int doc_id, int user_id, const char *content, int base_version, int *out_new_version);

#endif
