CC ?= gcc
EXTRA_CFLAGS ?=
EXTRA_LDFLAGS ?=
CFLAGS = -std=gnu11 -D_GNU_SOURCE -O2 -g -Wall -Wextra -Wpedantic -Wno-format-truncation -Werror -Iinclude -pthread -MMD -MP $(EXTRA_CFLAGS)
LDFLAGS = -pthread $(EXTRA_LDFLAGS)

BUILD = build
BIN = $(BUILD)/chttpd

LIB_SRC = src/http.c src/response.c src/server.c src/stats.c
LIB_OBJ = $(LIB_SRC:src/%.c=$(BUILD)/%.o)
MAIN_OBJ = $(BUILD)/main.o

TEST_BINS = $(BUILD)/test_http $(BUILD)/test_server

PORT ?= 8080
ROOT ?= www

.PHONY: all test run asan clean

all: $(BIN)

$(BIN): $(MAIN_OBJ) $(LIB_OBJ)
	$(CC) $^ -o $@ $(LDFLAGS)

$(BUILD)/%.o: src/%.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/test_%.o: tests/test_%.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/test_http: $(BUILD)/test_http.o $(LIB_OBJ)
	$(CC) $^ -o $@ $(LDFLAGS)

$(BUILD)/test_server: $(BUILD)/test_server.o $(LIB_OBJ)
	$(CC) $^ -o $@ $(LDFLAGS)

$(BUILD):
	mkdir -p $(BUILD)

test: $(TEST_BINS)
	./$(BUILD)/test_http
	./$(BUILD)/test_server
	./$(BUILD)/test_server pool

run: $(BIN)
	./$(BIN) -p $(PORT) -r $(ROOT)

asan:
	$(MAKE) clean
	$(MAKE) test EXTRA_CFLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer" EXTRA_LDFLAGS="-fsanitize=address,undefined"
	$(MAKE) clean

clean:
	rm -rf $(BUILD)

-include $(wildcard $(BUILD)/*.d)