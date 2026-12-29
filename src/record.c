#include "record.h"

#include <string.h>

#define RECORD_COUNT_SIZE 2
#define RECORD_TYPE_SIZE 1
#define RECORD_INTEGER_SIZE 8
#define RECORD_TEXT_LENGTH_SIZE 2

static void write_uint16(unsigned char *buffer, uint16_t value) {
    buffer[0] = (unsigned char)value;
    buffer[1] = (unsigned char)(value >> 8);
}

static uint16_t read_uint16(const unsigned char *buffer) {
    return (uint16_t)(buffer[0] | ((uint16_t)buffer[1] << 8));
}

int record_serialize(
    const TableSchema *schema,
    const SQLValue *values,
    unsigned char *buffer,
    size_t capacity,
    uint16_t *record_length
) {
    if (schema == NULL || values == NULL || buffer == NULL ||
        record_length == NULL ||
        schema->column_count > SQL_MAX_COLUMNS) {
        return -1;
    }

    if (capacity > UINT16_MAX) {
        capacity = UINT16_MAX;
    }

    if (capacity < RECORD_COUNT_SIZE) {
        return 1;
    }

    write_uint16(buffer, (uint16_t)schema->column_count);

    size_t position = RECORD_COUNT_SIZE;

    for (size_t i = 0; i < schema->column_count; i++) {
        const SQLValue *value = &values[i];

        if (value->type != schema->columns[i].type) {
            return -1;
        }

        if (value->type == COLUMN_TYPE_INTEGER) {
            if (capacity - position <
                RECORD_TYPE_SIZE + RECORD_INTEGER_SIZE) {
                return 1;
            }

            buffer[position++] = COLUMN_TYPE_INTEGER;

            uint64_t bits = (uint64_t)value->data.integer_value;

            for (int byte = 0; byte < RECORD_INTEGER_SIZE; byte++) {
                buffer[position++] = (unsigned char)(bits >> (8 * byte));
            }
        } else {
            size_t length = strlen(value->data.text_value);

            if (capacity - position <
                RECORD_TYPE_SIZE + RECORD_TEXT_LENGTH_SIZE + length) {
                return 1;
            }

            buffer[position++] = COLUMN_TYPE_TEXT;
            write_uint16(buffer + position, (uint16_t)length);
            position += RECORD_TEXT_LENGTH_SIZE;
            memcpy(buffer + position, value->data.text_value, length);
            position += length;
        }
    }

    *record_length = (uint16_t)position;

    return 0;
}

int record_deserialize(
    const TableSchema *schema,
    const unsigned char *buffer,
    uint16_t record_length,
    SQLValue *values
) {
    if (schema == NULL || buffer == NULL || values == NULL ||
        record_length < RECORD_COUNT_SIZE ||
        read_uint16(buffer) != schema->column_count) {
        return -1;
    }

    size_t position = RECORD_COUNT_SIZE;

    for (size_t i = 0; i < schema->column_count; i++) {
        size_t remaining = record_length - position;

        if (remaining < RECORD_TYPE_SIZE ||
            buffer[position] != (unsigned char)schema->columns[i].type) {
            return -1;
        }

        position += RECORD_TYPE_SIZE;
        remaining -= RECORD_TYPE_SIZE;
        values[i].type = schema->columns[i].type;

        if (values[i].type == COLUMN_TYPE_INTEGER) {
            if (remaining < RECORD_INTEGER_SIZE) {
                return -1;
            }

            uint64_t bits = 0;

            for (int byte = 0; byte < RECORD_INTEGER_SIZE; byte++) {
                bits |= (uint64_t)buffer[position++] << (8 * byte);
            }

            values[i].data.integer_value = (int64_t)bits;
        } else {
            if (remaining < RECORD_TEXT_LENGTH_SIZE) {
                return -1;
            }

            size_t length = read_uint16(buffer + position);

            position += RECORD_TEXT_LENGTH_SIZE;
            remaining -= RECORD_TEXT_LENGTH_SIZE;

            if (length > remaining || length >= SQL_MAX_VALUE_LENGTH) {
                return -1;
            }

            memcpy(values[i].data.text_value, buffer + position, length);
            values[i].data.text_value[length] = '\0';
            position += length;
        }
    }

    return position == record_length ? 0 : -1;
}
