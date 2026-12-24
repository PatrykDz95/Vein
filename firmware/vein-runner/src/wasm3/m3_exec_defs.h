//
//  m3_exec_defs.h
//
//  Created by Steven Massey on 5/1/19.
//  Copyright © 2019 Steven Massey. All rights reserved.
//

#ifndef m3_exec_defs_h
#define m3_exec_defs_h

#include "m3_core.h"

d_m3BeginExternC

#define m3MemData(mem)              (u8*)(((M3MemoryHeader*)(mem))+1)
#define m3MemRuntime(mem)           (((M3MemoryHeader*)(mem))->runtime)
#define m3MemInfo(mem)              (((M3MemoryHeader*)(mem))->memory)

#define d_m3BaseOpSig               pc_t _pc, m3stack_t _sp, M3MemoryHeader * _mem, m3reg_t _r0
#define d_m3BaseOpArgs              _sp, _mem, _r0
#define d_m3BaseOpAllArgs           _pc, _sp, _mem, _r0
#define d_m3BaseOpDefaultArgs       0
#define d_m3BaseClearRegisters      _r0 = 0;
#define d_m3BaseCstr                ""

#define d_m3ExpOpSig(...)           d_m3BaseOpSig, __VA_ARGS__
#define d_m3ExpOpArgs(...)          d_m3BaseOpArgs, __VA_ARGS__
#define d_m3ExpOpAllArgs(...)       d_m3BaseOpAllArgs, __VA_ARGS__
#define d_m3ExpOpDefaultArgs(...)   d_m3BaseOpDefaultArgs, __VA_ARGS__
#define d_m3ExpClearRegisters(...)  d_m3BaseClearRegisters; __VA_ARGS__

#if d_m3HasFloat
#  define d_m3OpSig                 d_m3ExpOpSig            (f64 _fp0)
#  define d_m3OpArgs                d_m3ExpOpArgs           (_fp0)
#  define d_m3OpAllArgs             d_m3ExpOpAllArgs        (_fp0)
#  define d_m3OpDefaultArgs         d_m3ExpOpDefaultArgs    (0.)
#  define d_m3ClearRegisters        d_m3ExpClearRegisters   (_fp0 = 0.;)
#else
#  define d_m3OpSig                 d_m3BaseOpSig
#  define d_m3OpArgs                d_m3BaseOpArgs
#  define d_m3OpAllArgs             d_m3BaseOpAllArgs
#  define d_m3OpDefaultArgs         d_m3BaseOpDefaultArgs
#  define d_m3ClearRegisters        d_m3BaseClearRegisters
#endif


#define d_m3RetSig                  static inline m3ret_t vectorcall
#if (d_m3EnableOpProfiling || d_m3EnableOpTracing)
typedef m3ret_t(vectorcall* IM3Operation)(d_m3OpSig, cstr_t i_operationName);
#  define d_m3Op(NAME)              M3_NO_UBSAN d_m3RetSig op_##NAME (d_m3OpSig, cstr_t i_operationName)

#  define nextOpImpl()              ((IM3Operation)(* _pc))(_pc + 1, d_m3OpArgs, __FUNCTION__)
#  define jumpOpImpl(PC)            ((IM3Operation)(*  PC))( PC + 1, d_m3OpArgs, __FUNCTION__)
#else
typedef m3ret_t(vectorcall* IM3Operation)(d_m3OpSig);
#  define d_m3Op(NAME)              M3_NO_UBSAN d_m3RetSig op_##NAME (d_m3OpSig)

#  define nextOpImpl()              ((IM3Operation)(* _pc))(_pc + 1, d_m3OpArgs)
#  define jumpOpImpl(PC)            ((IM3Operation)(*  PC))( PC + 1, d_m3OpArgs)
#endif

// vein-runner: without guaranteed tail calls (Xtensa, Cortex-M0+) an operation that calls the
// next one nests a C frame, so a program needed C stack in proportion to how much code ran
// between returns: up to 130 KB. So operations still call the next one directly, which is the
// fastest way through, but once they are d_m3BounceBudget bytes below the nearest dispatch loop
// the next operation's pc and registers go back to that loop instead (a trampoline). Calls,
// loops and try blocks dispatch their bodies in a nested loop, as they always did, so the C stack
// grows with those alone.
#ifndef d_m3UseTrampoline
#  define d_m3UseTrampoline         (!M3_GUARANTEED_TAIL_CALL && !(d_m3EnableOpProfiling || d_m3EnableOpTracing))
#endif
#ifndef d_m3BounceBudget
#  define d_m3BounceBudget          256
#endif

#if d_m3UseTrampoline
typedef struct M3Bounce
{
    pc_t                pc;         // the slot of the operation to run next
    m3stack_t           sp;
    M3MemoryHeader *    mem;
    m3reg_t             r0;
#  if d_m3HasFloat
    f64                 fp0;
#  endif
}
M3Bounce;

extern M3Bounce m3_bounce;          // one program runs at a time
extern char * m3_bounceBelow;       // operations deeper than this bounce
extern const char m3_bounceNext [];
#  define m3BounceNext              ((m3ret_t) m3_bounceNext)

static inline m3ret_t m3_Bounce (d_m3OpSig)
{
    m3_bounce.pc = _pc;
    m3_bounce.sp = _sp;
    m3_bounce.mem = _mem;
    m3_bounce.r0 = _r0;
#  if d_m3HasFloat
    m3_bounce.fp0 = _fp0;
#  endif
    return m3BounceNext;
}

// Runs OP, whose immediates start at _pc, and whatever follows it until one returns for real:
// a trap, a loop's continue, the end of a function.
static inline m3ret_t m3_RunOp (IM3Operation i_op, d_m3OpSig)
{
    char * outer = m3_bounceBelow;
    m3_bounceBelow = (char *) __builtin_frame_address (0) - d_m3BounceBudget;
    m3ret_t r = i_op (_pc, d_m3OpArgs);
    while (r == m3BounceNext) {
        pc_t pc = m3_bounce.pc;
#  if d_m3HasFloat
        r = ((IM3Operation)(* pc))(pc + 1, m3_bounce.sp, m3_bounce.mem, m3_bounce.r0, m3_bounce.fp0);
#  else
        r = ((IM3Operation)(* pc))(pc + 1, m3_bounce.sp, m3_bounce.mem, m3_bounce.r0);
#  endif
    }
    m3_bounceBelow = outer;
    return r;
}

// The same for the operation in the slot at _pc.
#  define m3_Run(PC, ...)           m3_RunOp ((IM3Operation)(* (PC)), (PC) + 1, __VA_ARGS__)

#  if d_m3BounceBudget > 0
#    define m3_Next(PC)             return ((char *) __builtin_frame_address (0) > m3_bounceBelow) ? \
                                        ((IM3Operation)(* (PC)))((PC) + 1, d_m3OpArgs) : m3_Bounce ((PC), d_m3OpArgs)
#  else
#    define m3_Next(PC)             return m3_Bounce ((PC), d_m3OpArgs)
#  endif

#  undef nextOpImpl
#  undef jumpOpImpl
#  define nextOpImpl()              m3_Run (_pc, d_m3OpArgs)
#  define jumpOpImpl(PC)            m3_Run ((pc_t)(PC), d_m3OpArgs)
#  define nextOpDirect()            m3_Next (_pc)
#  define jumpOpDirect(PC)          m3_Next ((pc_t)(PC))
#else
#define nextOpDirect()              M3_MUSTTAIL return nextOpImpl()
#define jumpOpDirect(PC)            M3_MUSTTAIL return jumpOpImpl((pc_t)(PC))
#endif

#if (d_m3EnableOpProfiling || d_m3EnableOpTracing)
d_m3RetSig RunCode (d_m3OpSig, cstr_t i_operationName)
#else
d_m3RetSig RunCode (d_m3OpSig)
#endif
{
#if d_m3UseTrampoline
    return nextOpImpl();
#else
    nextOpDirect();
#endif
}

d_m3EndExternC

#endif // m3_exec_defs_h
