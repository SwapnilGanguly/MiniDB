# Compiler
CC = gcc

# Compiler flags
CFLAGS = -Wall -Wextra -Werror -std=c11 -O2 -g -pthread -Iinclude

# Extra flags for `make sanitize`
SANITIZE_FLAGS = -fsanitize=address,undefined -fno-sanitize-recover=all \
                 -fno-omit-frame-pointer

# Directories
SRC_DIR = src
TEST_DIR = tests
BUILD_DIR = build

# Executable name
TARGET = $(BUILD_DIR)/minidb

# Source files
SOURCES = $(wildcard $(SRC_DIR)/*.c)
HEADERS = $(wildcard include/*.h)
OBJECTS = $(patsubst $(SRC_DIR)/%.c,$(BUILD_DIR)/%.o,$(SOURCES))

# Everything except main.c is linked into each test program
LIB_OBJECTS = $(filter-out $(BUILD_DIR)/main.o,$(OBJECTS))
TESTS = $(patsubst $(TEST_DIR)/%.c,%,$(wildcard $(TEST_DIR)/test_*.c))

# Default target
all: $(TARGET)

# Link the application
$(TARGET): $(OBJECTS)
	@mkdir -p data
	$(CC) $(CFLAGS) $^ -o $@

# Compile a source file
$(BUILD_DIR)/%.o: $(SRC_DIR)/%.c $(HEADERS)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

# Compile a test program
$(BUILD_DIR)/test_%: $(TEST_DIR)/test_%.c $(LIB_OBJECTS) $(HEADERS)
	$(CC) $(CFLAGS) $< $(LIB_OBJECTS) -o $@

# Run the application
run: $(TARGET)
	./$(TARGET)

# Run every test. Use `make -j test` to run them in parallel.
test: $(TARGET) $(addprefix run-,$(TESTS))

# Run one test, for example `make run-test_sql`. Tests run inside the
# build directory, so their databases never mix with those in data/.
# Output is shown only if the test fails.
$(addprefix run-,$(TESTS)): run-test_%: $(BUILD_DIR)/test_%
	@mkdir -p $(BUILD_DIR)/data
	@cd $(BUILD_DIR) && if ./test_$* > test_$*.log 2>&1; then \
		echo "PASS  test_$*"; \
	else \
		cat test_$*.log; echo "FAIL  test_$*"; exit 1; \
	fi

# This test starts the minidb program itself
run-test_integration: $(TARGET)

# Run every test with AddressSanitizer and UndefinedBehaviorSanitizer
sanitize:
	$(MAKE) test BUILD_DIR=build/sanitize CFLAGS="$(CFLAGS) $(SANITIZE_FLAGS)"

# Run the multi-threaded test with ThreadSanitizer, which finds data races
sanitize-threads:
	$(MAKE) run-test_concurrency BUILD_DIR=build/tsan \
		CFLAGS="$(CFLAGS) -fsanitize=thread"

# Measure performance. Nothing else should be running at the same time.
# The number of rounds can be changed: make bench ROUNDS=10
ROUNDS = 5

$(BUILD_DIR)/benchmark: bench/benchmark.c $(LIB_OBJECTS) $(HEADERS)
	$(CC) $(CFLAGS) $< $(LIB_OBJECTS) -o $@

bench: $(BUILD_DIR)/benchmark
	@mkdir -p $(BUILD_DIR)/data
	@cd $(BUILD_DIR) && ./benchmark $(ROUNDS)

# Remove compiled files
clean:
	rm -rf $(BUILD_DIR)

.PHONY: all run test bench sanitize sanitize-threads clean $(addprefix run-,$(TESTS))
