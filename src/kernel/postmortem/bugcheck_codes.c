#include "bugcheck_codes.h"

const char *bugcheck_code_name(uint32_t code)
{
  switch (code)
  {
#define PM_BC_NAME(ss, name, reason) \
  case BUGCHECK_##ss##_##name:       \
    return #ss "_" #name;
    PM_BUGCHECKS(PM_BC_NAME)
#undef PM_BC_NAME
  default:
    return "UNKNOWN_BUGCHECK";
  }
}

const char *bugcheck_subsystem_name(uint32_t code)
{
  switch (PM_CODE_SUBSYSTEM(code))
  {
#define PM_SS_NAME(name, value) \
  case value:                   \
    return #name;
    PM_SUBSYSTEMS(PM_SS_NAME)
#undef PM_SS_NAME
  default:
    return "UNKNOWN";
  }
}
