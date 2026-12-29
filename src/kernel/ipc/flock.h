#pragma once

#include <stdint.h>

int32_t flock_apply(int32_t ofd, int32_t operation);
void flock_release(int32_t ofd);
