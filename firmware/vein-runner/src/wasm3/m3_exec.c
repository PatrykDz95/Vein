//
//  m3_exec.c
//
//  Created by Steven Massey on 4/17/19.
//  Copyright © 2019 Steven Massey. All rights reserved.
//

// EMPTY FOR NOW

#include "m3_exec_defs.h"

#if d_m3UseTrampoline
// vein-runner: the registers an operation hands to the dispatch loop (see m3_exec_defs.h).
M3Bounce m3_bounce;
char * m3_bounceBelow;
const char m3_bounceNext [] = "[vein] next operation";
#endif
