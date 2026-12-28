# Cross-platform Makefile for Ubuntu/Linux and native Windows (MinGW-w64 / MSYS2 / Zig)
ifeq ($(OS),Windows_NT)
  WIN32 := 1
endif

ifeq ($(origin CC), default)
  ifneq ($(shell command -v gcc 2>/dev/null),)
    CC := gcc
  else ifneq ($(wildcard .tools/zig/zig),)
    CC := .tools/zig/zig cc
  endif
endif

CFLAGS_STRICT = -std=c17 -O2 -Wall -Wextra -Wpedantic -Iinclude -Ithird_party/sqlite -Ithird_party/cjson -Ithird_party/civetweb -Ithird_party/miniz
CFLAGS_3P = -O2 -w -Ithird_party/sqlite -Ithird_party/cjson -Ithird_party/civetweb -Ithird_party/miniz \
            -DSQLITE_THREADSAFE=1 -DSQLITE_OMIT_LOAD_EXTENSION=1 \
            -DNO_SSL -DNO_CGI -DUSE_STACK_SIZE=102400

ifeq ($(WIN32),1)
  LDFLAGS = -static-libgcc -lws2_32 -ladvapi32 -lpsapi -lm
  EXE_EXT = .exe
  BUILD_DIR ?= build-windows
else
  LDFLAGS = -pthread -lm -ldl
  EXE_EXT =
  BUILD_DIR ?= build
endif

DSA_SRCS = \
	src/tokenizer.c \
	src/rolling_hash.c \
	src/winnowing.c \
	src/merge_sort.c \
	src/intervals.c \
	src/inverted_index.c \
	src/passage_matcher.c \
	src/lcs.c \
	src/similarity.c \
	src/analytics.c

SERVICE_SRCS = \
	src/doc_parser.c \
	src/http_client.c \
	src/repository.c \
	src/reference_extractor.c \
	src/academic_search.c \
	src/fulltext_retriever.c \
	src/hybrid_engine.c \
	src/online_analysis.c \
	src/bulk_importer.c \
	src/report.c \
	src/http_server.c

TP_SRCS = \
	third_party/sqlite/sqlite3.c \
	third_party/cjson/cJSON.c \
	third_party/civetweb/civetweb.c \
	third_party/miniz/miniz.c

DSA_OBJS = $(patsubst src/%.c,$(BUILD_DIR)/%.o,$(DSA_SRCS))
SERVICE_OBJS = $(patsubst src/%.c,$(BUILD_DIR)/%.o,$(SERVICE_SRCS))
TP_OBJS = $(BUILD_DIR)/sqlite3.o $(BUILD_DIR)/cJSON.o $(BUILD_DIR)/civetweb.o $(BUILD_DIR)/miniz.o
MAIN_OBJ = $(BUILD_DIR)/main.o

TARGET = scholartrace$(EXE_EXT)
TEST_BIN = $(BUILD_DIR)/test_scholartrace$(EXE_EXT)
BENCH_BIN = $(BUILD_DIR)/benchmark_c$(EXE_EXT)

.PHONY: all test bench clean

all: $(TARGET)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

HEADERS = $(wildcard include/*.h)

$(BUILD_DIR)/%.o: src/%.c $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CFLAGS_STRICT) -c $< -o $@

$(BUILD_DIR)/sqlite3.o: third_party/sqlite/sqlite3.c | $(BUILD_DIR)
	$(CC) $(CFLAGS_3P) -c $< -o $@

$(BUILD_DIR)/cJSON.o: third_party/cjson/cJSON.c | $(BUILD_DIR)
	$(CC) $(CFLAGS_3P) -c $< -o $@

$(BUILD_DIR)/civetweb.o: third_party/civetweb/civetweb.c | $(BUILD_DIR)
	$(CC) $(CFLAGS_3P) -c $< -o $@

$(BUILD_DIR)/miniz.o: third_party/miniz/miniz.c | $(BUILD_DIR)
	$(CC) $(CFLAGS_3P) -c $< -o $@

$(TARGET): $(DSA_OBJS) $(SERVICE_OBJS) $(MAIN_OBJ) $(TP_OBJS)
	$(CC) $(DSA_OBJS) $(SERVICE_OBJS) $(MAIN_OBJ) $(TP_OBJS) $(LDFLAGS) -o $@

$(TEST_BIN): tests/test_scholartrace.c $(DSA_OBJS) $(SERVICE_OBJS) $(TP_OBJS) | $(BUILD_DIR)
	$(CC) $(CFLAGS_STRICT) tests/test_scholartrace.c $(DSA_OBJS) $(SERVICE_OBJS) $(TP_OBJS) $(LDFLAGS) -o $@

$(BENCH_BIN): bench/benchmark_c.c $(DSA_OBJS) $(BUILD_DIR)/cJSON.o | $(BUILD_DIR)
	$(CC) $(CFLAGS_STRICT) bench/benchmark_c.c $(DSA_OBJS) $(BUILD_DIR)/cJSON.o $(LDFLAGS) -o $@

test: $(TEST_BIN)
	./$(TEST_BIN)

bench: $(BENCH_BIN)
	./$(BENCH_BIN)

clean:
	rm -rf build build-windows build-win scholartrace scholartrace.exe scholartrace.pdb tokenizer.lib
