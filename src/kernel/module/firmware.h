#pragma once

#include <stdbool.h>
#include <stdint.h>

bool firmware_load(const char *name, void **data, uint64_t *size);
void firmware_free(void *data);
