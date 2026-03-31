#include "db.h"
#include "common.h"

#include <openssl/sha.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *xstrdup(const char *s) {
    size_t n = strlen(s);
    char *out = calloc(n + 1, 1);
    if (!out) {
        return NULL;
    }
    memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

static int exec_sql(sqlite3 *db, const char *sql) {
    char *err = NULL;
    int rc = sqlite3_exec(db, sql, NULL, NULL, &err);
    if (rc != SQLITE_OK) {
        if (err) {
            fprintf(stderr, "sqlite error: %s\n", err);
            sqlite3_free(err);
        }
        return -1;
    }
    return 0;
}

static int hash_password(const char *password, const char *salt_hex, char *out_hash_hex, size_t cap) {
    unsigned char digest[SHA256_DIGEST_LENGTH];
    char merged[512];

    if (snprintf(merged, sizeof(merged), "%s:%s", salt_hex, password) >= (int)sizeof(merged)) {
        return -1;
    }

    SHA256((const unsigned char *)merged, strlen(merged), digest);
    if (cap < SHA256_DIGEST_LENGTH * 2 + 1) {
        return -1;
    }
    for (size_t i = 0; i < SHA256_DIGEST_LENGTH; i++) {
        snprintf(out_hash_hex + i * 2, 3, "%02x", digest[i]);
    }
    out_hash_hex[SHA256_DIGEST_LENGTH * 2] = '\0';
    return 0;
}

int db_open(db_handle_t *db, const char *path) {
    if (sqlite3_open(path, &db->conn) != SQLITE_OK) {
        return -1;
    }
    if (exec_sql(db->conn, "PRAGMA journal_mode=WAL;") != 0) {
        return -1;
    }
    if (exec_sql(db->conn, "PRAGMA foreign_keys=ON;") != 0) {
        return -1;
    }
    return 0;
}

void db_close(db_handle_t *db) {
    if (db && db->conn) {
        sqlite3_close(db->conn);
        db->conn = NULL;
    }
}

int db_init_schema(db_handle_t *db) {
    const char *schema =
        "CREATE TABLE IF NOT EXISTS users ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " username TEXT NOT NULL UNIQUE,"
        " password_hash TEXT NOT NULL,"
        " salt TEXT NOT NULL,"
        " created_at INTEGER NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS sessions ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " token TEXT NOT NULL UNIQUE,"
        " user_id INTEGER NOT NULL,"
        " active INTEGER NOT NULL DEFAULT 1,"
        " created_at INTEGER NOT NULL,"
        " last_seen INTEGER NOT NULL,"
        " FOREIGN KEY(user_id) REFERENCES users(id)"
        ");"
        "CREATE TABLE IF NOT EXISTS documents ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " name TEXT NOT NULL UNIQUE,"
        " content TEXT NOT NULL DEFAULT '',"
        " current_version INTEGER NOT NULL DEFAULT 0,"
        " updated_at INTEGER NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS document_versions ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " document_id INTEGER NOT NULL,"
        " version INTEGER NOT NULL,"
        " user_id INTEGER NOT NULL,"
        " content TEXT NOT NULL,"
        " created_at INTEGER NOT NULL,"
        " UNIQUE(document_id, version),"
        " FOREIGN KEY(document_id) REFERENCES documents(id),"
        " FOREIGN KEY(user_id) REFERENCES users(id)"
        ");"
        "CREATE TABLE IF NOT EXISTS document_operations ("
        " id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " document_id INTEGER NOT NULL,"
        " op_id TEXT NOT NULL UNIQUE,"
        " user_id INTEGER NOT NULL,"
        " op_type TEXT NOT NULL,"
        " position INTEGER NOT NULL,"
        " delete_count INTEGER DEFAULT 0,"
        " content TEXT,"
        " created_at INTEGER NOT NULL,"
        " FOREIGN KEY(document_id) REFERENCES documents(id),"
        " FOREIGN KEY(user_id) REFERENCES users(id)"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_op_doc ON document_operations(document_id);"
        "CREATE INDEX IF NOT EXISTS idx_op_id ON document_operations(op_id);";
    return exec_sql(db->conn, schema);
}

int db_register_user(db_handle_t *db, const char *username, const char *password) {
    sqlite3_stmt *stmt = NULL;
    char salt[33];
    char hash[65];
    int rc;

    if (random_hex(salt, sizeof(salt)) != 0) {
        return -1;
    }
    if (hash_password(password, salt, hash, sizeof(hash)) != 0) {
        return -1;
    }

    rc = sqlite3_prepare_v2(db->conn,
                            "INSERT INTO users(username, password_hash, salt, created_at) VALUES(?,?,?,?)",
                            -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        return -1;
    }

    sqlite3_bind_text(stmt, 1, username, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, hash, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, salt, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, (sqlite3_int64)now_unix());

    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    
    if (rc == SQLITE_CONSTRAINT) {
        return -2;
    }
    return rc == SQLITE_DONE ? 0 : -1;
}

int db_authenticate_user(db_handle_t *db, const char *username, const char *password, int *out_user_id) {
    sqlite3_stmt *stmt = NULL;
    int rc;
    const unsigned char *hash_db;
    const unsigned char *salt_db;
    char calc[65];

    rc = sqlite3_prepare_v2(db->conn,
                            "SELECT id, password_hash, salt FROM users WHERE username=?",
                            -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        return -1;
    }
    sqlite3_bind_text(stmt, 1, username, -1, SQLITE_TRANSIENT);

    rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return -2;
    }

    int user_id = sqlite3_column_int(stmt, 0);
    hash_db = sqlite3_column_text(stmt, 1);
    salt_db = sqlite3_column_text(stmt, 2);
    if (!hash_db || !salt_db) {
        sqlite3_finalize(stmt);
        return -1;
    }

    if (hash_password(password, (const char *)salt_db, calc, sizeof(calc)) != 0) {
        sqlite3_finalize(stmt);
        return -1;
    }

    int ok = strcmp((const char *)hash_db, calc) == 0;
    sqlite3_finalize(stmt);

    if (!ok) {
        return -3;
    }

    *out_user_id = user_id;
    return 0;
}

int db_create_session(db_handle_t *db, int user_id, const char *token) {
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db->conn,
                                "INSERT INTO sessions(token, user_id, active, created_at, last_seen) VALUES(?,?,1,?,?)",
                                -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        return -1;
    }
    sqlite3_bind_text(stmt, 1, token, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 2, user_id);
    sqlite3_bind_int64(stmt, 3, (sqlite3_int64)now_unix());
    sqlite3_bind_int64(stmt, 4, (sqlite3_int64)now_unix());
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE ? 0 : -1;
}

int db_touch_session(db_handle_t *db, const char *token) {
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db->conn,
                                "UPDATE sessions SET last_seen=? WHERE token=? AND active=1",
                                -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        return -1;
    }
    sqlite3_bind_int64(stmt, 1, (sqlite3_int64)now_unix());
    sqlite3_bind_text(stmt, 2, token, -1, SQLITE_TRANSIENT);
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE ? 0 : -1;
}

int db_close_session(db_handle_t *db, const char *token) {
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db->conn,
                                "UPDATE sessions SET active=0, last_seen=? WHERE token=?",
                                -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        return -1;
    }
    sqlite3_bind_int64(stmt, 1, (sqlite3_int64)now_unix());
    sqlite3_bind_text(stmt, 2, token, -1, SQLITE_TRANSIENT);
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE ? 0 : -1;
}

int db_get_or_create_document(db_handle_t *db, const char *name, int *out_doc_id, char **out_content, int *out_version) {
    sqlite3_stmt *stmt = NULL;
    int rc;

    rc = sqlite3_prepare_v2(db->conn,
                            "SELECT id, content, current_version FROM documents WHERE name=?",
                            -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        return -1;
    }
    sqlite3_bind_text(stmt, 1, name, -1, SQLITE_TRANSIENT);

    rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        *out_doc_id = sqlite3_column_int(stmt, 0);
        const unsigned char *content = sqlite3_column_text(stmt, 1);
        *out_version = sqlite3_column_int(stmt, 2);
        *out_content = xstrdup((const char *)(content ? content : (const unsigned char *)""));
        sqlite3_finalize(stmt);
        return *out_content ? 0 : -1;
    }
    sqlite3_finalize(stmt);

    rc = sqlite3_prepare_v2(db->conn,
                            "INSERT INTO documents(name, content, current_version, updated_at) VALUES(?, '', 0, ?)",
                            -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        return -1;
    }
    sqlite3_bind_text(stmt, 1, name, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)now_unix());
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return -1;
    }

    rc = sqlite3_prepare_v2(db->conn,
                            "SELECT id, content, current_version FROM documents WHERE name=?",
                            -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        return -1;
    }
    sqlite3_bind_text(stmt, 1, name, -1, SQLITE_TRANSIENT);
    rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return -1;
    }

    *out_doc_id = sqlite3_column_int(stmt, 0);
    *out_version = sqlite3_column_int(stmt, 2);
    *out_content = xstrdup("");
    sqlite3_finalize(stmt);
    return *out_content ? 0 : -1;
}

int db_get_document_by_id(db_handle_t *db, int doc_id, char **out_name, char **out_content, int *out_version) {
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db->conn,
                                "SELECT name, content, current_version FROM documents WHERE id=?",
                                -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        return -1;
    }
    sqlite3_bind_int(stmt, 1, doc_id);

    rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        return -1;
    }

    const unsigned char *name = sqlite3_column_text(stmt, 0);
    const unsigned char *content = sqlite3_column_text(stmt, 1);
    *out_version = sqlite3_column_int(stmt, 2);
    *out_name = xstrdup((const char *)(name ? name : (const unsigned char *)""));
    *out_content = xstrdup((const char *)(content ? content : (const unsigned char *)""));
    sqlite3_finalize(stmt);

    if (!*out_name || !*out_content) {
        free(*out_name);
        free(*out_content);
        return -1;
    }
    return 0;
}

int db_apply_edit(db_handle_t *db, int doc_id, int user_id, const char *content, int base_version, int *out_new_version) {
    sqlite3_stmt *stmt = NULL;
    int rc;
    int cur_version;

    if (exec_sql(db->conn, "BEGIN IMMEDIATE TRANSACTION;") != 0) {
        return -1;
    }

    rc = sqlite3_prepare_v2(db->conn,
                            "SELECT current_version FROM documents WHERE id=?",
                            -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        exec_sql(db->conn, "ROLLBACK;");
        return -1;
    }
    sqlite3_bind_int(stmt, 1, doc_id);
    rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        sqlite3_finalize(stmt);
        exec_sql(db->conn, "ROLLBACK;");
        return -1;
    }
    cur_version = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);

    if (cur_version != base_version) {
        exec_sql(db->conn, "ROLLBACK;");
        return -2;
    }

    int new_version = cur_version + 1;

    rc = sqlite3_prepare_v2(db->conn,
                            "UPDATE documents SET content=?, current_version=?, updated_at=? WHERE id=?",
                            -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        exec_sql(db->conn, "ROLLBACK;");
        return -1;
    }
    sqlite3_bind_text(stmt, 1, content, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 2, new_version);
    sqlite3_bind_int64(stmt, 3, (sqlite3_int64)now_unix());
    sqlite3_bind_int(stmt, 4, doc_id);
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        exec_sql(db->conn, "ROLLBACK;");
        return -1;
    }

    rc = sqlite3_prepare_v2(db->conn,
                            "INSERT INTO document_versions(document_id, version, user_id, content, created_at) VALUES(?,?,?,?,?)",
                            -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        exec_sql(db->conn, "ROLLBACK;");
        return -1;
    }
    sqlite3_bind_int(stmt, 1, doc_id);
    sqlite3_bind_int(stmt, 2, new_version);
    sqlite3_bind_int(stmt, 3, user_id);
    sqlite3_bind_text(stmt, 4, content, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 5, (sqlite3_int64)now_unix());
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        exec_sql(db->conn, "ROLLBACK;");
        return -1;
    }

    if (exec_sql(db->conn, "COMMIT;") != 0) {
        exec_sql(db->conn, "ROLLBACK;");
        return -1;
    }

    *out_new_version = new_version;
    return 0;
}
