CC = gcc
CFLAGS = -Wall -Wextra -Wpedantic -std=c11 -O2 -g -Iinclude
LDFLAGS = -lpthread -lsqlite3 -lcrypto

SRC_COMMON = src/common.c src/websocket.c src/db.c src/protocol.c
SRC_SERVER = src/server.c

BIN_DIR = build
SERVER_BIN = $(BIN_DIR)/collab_server

.PHONY: all clean test

all: $(SERVER_BIN)

$(BIN_DIR):
	mkdir -p $(BIN_DIR)

$(SERVER_BIN): $(SRC_COMMON) $(SRC_SERVER) | $(BIN_DIR)
	$(CC) $(CFLAGS) -o $@ $(SRC_COMMON) $(SRC_SERVER) $(LDFLAGS)

clean:
	rm -rf $(BIN_DIR)

test: all
	bash tests/run_tests.sh
