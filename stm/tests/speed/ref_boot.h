#pragma once
// Existing CAN fixtures model the previously installed 50:1 arm and bare J6.
// The gear integration suite instead starts with an empty configuration log.
#ifndef REF_GEAR_TEST
#define REF_LEGACY_GEAR_FIXTURE
#endif
#include <cstdint>
#ifndef REF_VERSION
#define REF_VERSION "1.0.0"
#endif
typedef struct { uint32_t slot,version,previous,reason; bool trial; } ref_boot_info_t;
inline ref_boot_info_t bootInfo={0,1000000,0,0,false};
inline bool ref_boot_info(ref_boot_info_t* out){ *out=bootInfo;return true; }
inline bool rebootRequested=false;
inline void ref_boot_request_update(){ rebootRequested=true; }
