#pragma once
#include <stdint.h>

struct user_info {
  char name[32];
  uint32_t uid;
  uint32_t gid;
  char home[64];
  char shell[64];
};
