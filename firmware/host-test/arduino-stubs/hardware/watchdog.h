#pragma once
#include <stdint.h>
typedef struct { volatile uint32_t ctrl, load, reason, scratch[8], tick; } watchdog_hw_t;
extern watchdog_hw_t* watchdog_hw;
