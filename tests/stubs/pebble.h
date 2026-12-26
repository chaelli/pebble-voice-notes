// Host stand-in for the parts of the Pebble SDK that notes.c uses, with the
// SDK's values.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

typedef int32_t status_t;
#define S_SUCCESS 0
#define E_INTERNAL (-3)
#define E_OUT_OF_STORAGE (-6)
#define E_DOES_NOT_EXIST (-9)
#define PERSIST_DATA_MAX_LENGTH 256
#define APP_LOG_LEVEL_INFO 0
#define APP_LOG(level, ...) (printf(__VA_ARGS__), printf("\n"))

size_t persist_get_max_size(void);
bool persist_exists(const uint32_t key);
int persist_read_data(const uint32_t key, void *buffer, const size_t buffer_size);
int persist_write_data(const uint32_t key, const void *data, const size_t size);
status_t persist_delete(const uint32_t key);
