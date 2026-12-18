# Compiler
CC = gcc

# Compiler flags
CFLAGS = -Wall -Wextra -Werror -std=c11 -g -Iinclude

# Directories
SRC_DIR = src
BUILD_DIR = build

# Executable name
TARGET = $(BUILD_DIR)/minidb

# Source files
SOURCES = $(wildcard $(SRC_DIR)/*.c)

# Default target
all: $(TARGET)

# Compile the application
$(TARGET): $(SOURCES)
	mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $(SOURCES) -o $(TARGET)

# Run the application
run: $(TARGET)
	./$(TARGET)

# Remove compiled files
clean:
	rm -f $(TARGET)

.PHONY: all run clean