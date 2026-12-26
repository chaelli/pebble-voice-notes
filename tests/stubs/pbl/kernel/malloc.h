#pragma once
#include <stdlib.h>
#include <string.h>
#define pbl_malloc(size) malloc(size)
#define pbl_free(pointer) free(pointer)
#define pbl_strdup_check(text) strdup(text)
