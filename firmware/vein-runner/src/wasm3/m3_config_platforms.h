//
//  m3_config_platforms.h
//
//  Created by Volodymyr Shymanskyy on 11/20/19.
//  Copyright © 2019 Volodymyr Shymanskyy. All rights reserved.
//

#ifndef m3_config_platforms_h
#define m3_config_platforms_h

#include "wasm3_defs.h"

/*
 * Internal helpers
 */

#if !defined(__cplusplus) || defined(_MSC_VER)
#  define not      !
#  define and      &&
#  define or       ||
#endif

/*
 * Detect/define features
 */

#if defined(M3_COMPILER_MSVC)
#  include <stdint.h>
#  if UINTPTR_MAX == 0xFFFFFFFF
#    define M3_SIZEOF_PTR 4
#  elif UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
#    define M3_SIZEOF_PTR 8
#  else
#    error "Pointer size not supported"
#  endif
#elif defined(__SIZEOF_POINTER__)
#  define M3_SIZEOF_PTR __SIZEOF_POINTER__
#else
#  error "Pointer size not detected"
#endif

#if defined(M3_BIG_ENDIAN)
#  define M3_BSWAP_u8(X)  {}
#  define M3_BSWAP_u16(X) { (X)=m3_bswap16((X)); }
#  define M3_BSWAP_u32(X) { (X)=m3_bswap32((X)); }
#  define M3_BSWAP_u64(X) { (X)=m3_bswap64((X)); }
#  define M3_BSWAP_i8(X)  {}
#  define M3_BSWAP_i16(X) M3_BSWAP_u16(X)
#  define M3_BSWAP_i32(X) M3_BSWAP_u32(X)
#  define M3_BSWAP_i64(X) M3_BSWAP_u64(X)
#  define M3_BSWAP_f32(X) { union { f32 f; u32 i; } u; u.f = (X); M3_BSWAP_u32(u.i); (X) = u.f; }
#  define M3_BSWAP_f64(X) { union { f64 f; u64 i; } u; u.f = (X); M3_BSWAP_u64(u.i); (X) = u.f; }
#else
#  define M3_BSWAP_u8(X)  {}
#  define M3_BSWAP_u16(x) {}
#  define M3_BSWAP_u32(x) {}
#  define M3_BSWAP_u64(x) {}
#  define M3_BSWAP_i8(X)  {}
#  define M3_BSWAP_i16(X) {}
#  define M3_BSWAP_i32(X) {}
#  define M3_BSWAP_i64(X) {}
#  define M3_BSWAP_f32(X) {}
#  define M3_BSWAP_f64(X) {}
#endif

#if defined(M3_COMPILER_MSVC)
#  define M3_WEAK //__declspec(selectany)
#  define M3_NO_UBSAN
#  define M3_NOINLINE
#elif defined(__MINGW32__) || defined(__CYGWIN__)
#  define M3_WEAK //__attribute__((selectany))
#  define M3_NO_UBSAN
#  define M3_NOINLINE   __attribute__((noinline))
#else
#  define M3_WEAK       __attribute__((weak))
#  define M3_NO_UBSAN   //__attribute__((no_sanitize("undefined")))
// Workaround for Cosmopolitan noinline conflict: https://github.com/jart/cosmopolitan/issues/310
#  if defined(noinline)
#    define M3_NOINLINE   noinline
#  else
#    define M3_NOINLINE   __attribute__((noinline))
#  endif
#endif

#if !defined(M3_HAS_TAIL_CALL)
// vein-runner: Xtensa (ESP32, ESP32-S3) and Thumb-1 (Cortex-M0+, RP2040) GCC cannot sibling-call
// through a function pointer, so musttail is a compile error there ("cannot tail-call").
#  if defined(__m68k__) || defined(__microblaze__) || defined(__powerpc__) || defined(__sh__) || \
      defined(__XTENSA__) || (defined(__thumb__) && !defined(__thumb2__))
#    define M3_HAS_TAIL_CALL 0
#  else
#    define M3_HAS_TAIL_CALL 1
#  endif
#endif

#if M3_HAS_TAIL_CALL && M3_COMPILER_HAS_ATTRIBUTE(musttail)
#  define M3_MUSTTAIL __attribute__((musttail))
#  define M3_GUARANTEED_TAIL_CALL 1
#else
#  define M3_MUSTTAIL
// Without musttail a tail call happens only if the compiler feels like emitting one,
// and that is not something we can predict: GCC on x86-64 does it at -O3, but on
// ppc64 and alpha it does not (indirect sibling calls are restricted by those ABIs),
// and MSVC does not reliably anywhere. The interpreter merely runs slower when a
// dispatch isn't tail-called, but return_call would lose the frame it reuses -- so
// only claim a guarantee when the compiler actually gives one. GCC 15 has musttail.
// Builders who know their target sibling-calls can force it with -Dd_m3CanTailCall=1.
#  define M3_GUARANTEED_TAIL_CALL 0
#endif

#ifndef M3_THREAD_LOCAL
// vein-runner: none on microcontrollers. arduino-pico does not link __thread (no __tls0_base),
// and the one use outside m3_host_posix.h, the native stack base, must be read afresh each time:
// the runner gives every program a new stack.
#  if defined(ARDUINO) || defined(ESP_PLATFORM) || defined(PICO_BUILD)
#    define M3_THREAD_LOCAL
#    define M3_HAS_THREAD_LOCAL 0
#  elif defined(M3_COMPILER_MSVC)
#    define M3_THREAD_LOCAL __declspec(thread)
#    define M3_HAS_THREAD_LOCAL 1
#  elif defined(__GNUC__) || defined(__clang__)
#    define M3_THREAD_LOCAL __thread
#    define M3_HAS_THREAD_LOCAL 1
#  else
#    define M3_THREAD_LOCAL
#    define M3_HAS_THREAD_LOCAL 0
#  endif
#endif

// A cheap read of the current native stack pointer, used to bound recursion
// depth (see d_m3MaxNativeStack). Both the low-water mark and the per-call
// probe must use this same primitive so they measure the same stack -- notably
// __builtin_frame_address reads the real machine stack even when ASan relocates
// locals to its heap "fake stack".
#if defined(__GNUC__) || defined(__clang__)
#  define m3_NativeStackPtr()   ((void*) __builtin_frame_address (0))
#elif defined(_MSC_VER)
#  include <intrin.h>
#  define m3_NativeStackPtr()   (_AddressOfReturnAddress ())
#else
#  define m3_NativeStackPtr()   ((void*) & (volatile char){ 0 })
#endif

#ifndef M3_MIN
#  define M3_MIN(A,B) (((A) < (B)) ? (A) : (B))
#endif
#ifndef M3_MAX
#  define M3_MAX(A,B) (((A) > (B)) ? (A) : (B))
#endif

#define M3_INIT(field) memset(&field, 0, sizeof(field))

#define M3_COUNT_OF(x) ((sizeof(x)/sizeof(0[x])) / ((size_t)(!(sizeof(x) % sizeof(0[x])))))

#if defined(__AVR__)

#  include <inttypes.h>

#  define PRIu64         "llu"
#  define PRIi64         "lli"

#  define d_m3ShortTypesDefined
typedef double         f64;
typedef float          f32;
typedef uint64_t       u64;
typedef int64_t        i64;
typedef uint32_t       u32;
typedef int32_t        i32;
typedef short unsigned u16;
typedef short          i16;
typedef uint8_t        u8;
typedef int8_t         i8;

#endif

/*
 * Apply settings
 */

#if defined(__SANITIZE_ADDRESS__) || M3_COMPILER_HAS_FEATURE(address_sanitizer)
#  define M3_HAS_ASAN 1
#else
#  define M3_HAS_ASAN 0
#endif

// preserve_none keeps nothing across a call, x19 included -- and x19 is the register
// AArch64 reserves for a frame base when a function both realigns its stack and has a
// dynamic alloca, which is what ASan's use-after-return check makes of every frame
// holding an address-taken local. The base pointer then does not survive a dispatch,
// and the frame it addressed is read back through whatever the callee left in x19.
// LLVM diagnoses the same conflict on x86-64 and refuses to compile it; on AArch64 it
// emits the code anyway. An instrumented build has no use for the convention regardless.
#if M3_COMPILER_HAS_ATTRIBUTE(preserve_none) && M3_GUARANTEED_TAIL_CALL && !M3_HAS_ASAN && \
  (defined(__x86_64__) || defined(__aarch64__))
#  define vectorcall   __attribute__((preserve_none))
#elif defined(M3_COMPILER_MSVC)
#  define vectorcall   // For MSVC, better not to specify any call convention
#elif defined(__x86_64__)
#  define vectorcall
//# elif defined(__riscv) && (__riscv_xlen == 64)
//#   define vectorcall
#elif defined(__MINGW32__)
#  define vectorcall
#elif defined(WIN32)
#  define vectorcall   __vectorcall
#elif defined(ESP8266)
#  include <c_types.h>
#  define vectorcall   //ICACHE_FLASH_ATTR
#elif defined(ESP32)
// vein-runner: a plain ESP32 has 128 KB of RAM for instructions apart from the rest, and the
// operations took 46 KB of it, all that was free and on some cores more. They run from flash there,
// through its 32 KB cache, and that RAM goes to the program's compiled code instead (m3_code.c),
// which would not fit beside Wi-Fi otherwise. An ESP32-C3 has one RAM for everything, 400 KB, of which
// they took 51: there they are the difference between 140 KB free with Wi-Fi on, too little for MQTT,
// and 190. An ESP32-S3 or C6 has 512 KB and keeps them in RAM, where they do not wait for the cache.
#  if defined(__has_include)
#    if __has_include("sdkconfig.h")
#      include "sdkconfig.h"
#    endif
#  endif
#  if defined(CONFIG_IDF_TARGET_ESP32) || defined(CONFIG_IDF_TARGET_ESP32C3)
#    define M3_OPS_IN_FLASH 1
#  endif
#  if defined(M3_IN_IRAM) || defined(M3_OPS_IN_FLASH)  // in IRAM already, or kept in flash
#    define vectorcall
#  else
#    include "esp_system.h"
#    define vectorcall   IRAM_ATTR
#  endif
#elif defined(FOMU)
#  define vectorcall   __attribute__((section(".ramtext")))
#endif

#ifndef vectorcall
#  define vectorcall
#endif


/*
 * Device-specific defaults
 */

// vein-runner: the same on every board and in the simulators. Blood inlines most of a program into
// vein_main, and at wasm3's 128 for boards such as the Pico the weather, knob and cloud examples
// did not compile; the cloud one takes nearly 256, wasm3's value for the ESP32. Doubled, for
// larger programs: 4 KB more RAM than 128 takes, in the runtime and the validator.
#ifndef d_m3MaxFunctionStackHeight
#  define d_m3MaxFunctionStackHeight            512
#endif

#ifndef d_m3FixedHeap
#  if defined(ARDUINO_AMEBA)
#    define d_m3FixedHeap                       (128*1024)
#  elif defined(BLUE_PILL) || defined(FOMU)
#    define d_m3FixedHeap                       (12*1024)
#  elif defined(ARDUINO_ARCH_ARC32) // Arduino 101
#    define d_m3FixedHeap                       (10*1024)
#  endif
#endif

/*
 * Platform-specific defaults
 */

// Which implementation of m3_host.h this build gets - see that header. A target
// counts as POSIX here only if it has the calls m3_host_posix.h makes, so the list
// is of operating systems rather than of "not Windows": a bare-metal or RTOS build,
// Emscripten and a Wasm self-hosting build all fall through to m3_host_none.h, which
// answers "cannot say" to everything and costs them nothing. Cosmopolitan is left
// out on purpose - one binary that starts on seven systems cannot pick one of these
// at compile time.
#if defined(__COSMOPOLITAN__) || defined(__wasi__)
// Use m3_host_none
#elif (defined(__linux__) || defined(__APPLE__) || defined(__ANDROID__) ||    \
       defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__) || \
       defined(__DragonFly__) || defined(__sun) || defined(_AIX) ||           \
       defined(__QNX__) || defined(__HAIKU__) || defined(__CYGWIN__))
#  ifndef d_m3HasPosixHost
#    define d_m3HasPosixHost 1
#  endif
#elif defined(_WIN32)
#  ifndef d_m3HasWin32Host
#    define d_m3HasWin32Host 1
#  endif
#endif

#ifndef d_m3HasWin32Host
#  define d_m3HasWin32Host 0
#endif
#ifndef d_m3HasPosixHost
#  define d_m3HasPosixHost 0
#endif

// Guarded memories ask the system to catch an access past the end of a linear memory,
// which takes address space to reserve and a way to catch the fault.
//
// AddressSanitizer claims SIGSEGV exclusively, so the fault a guarded memory is built
// around never reaches wasm3 and kills the process instead of becoming a trap. Such a
// build takes the bounds checks, which is also the path worth instrumenting: a
// reservation is a plain mapping that ASan cannot see into. Setting d_m3GuardedMemory
// explicitly still wins, for a process that has arranged to keep the signal.
#if M3_HAS_ASAN
#  ifndef d_m3GuardedMemory
#    define d_m3GuardedMemory                    0
#  endif
#endif

#if (d_m3HasPosixHost) || (d_m3HasWin32Host && defined(_MSC_VER))
#  if !(defined(d_m3FixedHeap) && d_m3FixedHeap) && !defined(__CYGWIN__)
#    if defined(__x86_64__) || defined(__aarch64__) || defined(_M_X64) || defined(_M_ARM64)
#      ifndef d_m3GuardedMemory
#        define d_m3GuardedMemory                1
#      endif
#    endif
#  endif
#endif

// Microcontrollers and other bare-metal targets, and any RTOS
// vein-runner: and the simulators (VEIN_SIM), so they run programs under the boards' limits.
#if defined(ARDUINO) || defined(PARTICLE) || defined(PLATFORMIO) || defined(__MBED__) || \
  defined(ESP8266) || defined(ESP32) || defined(BLUE_PILL) || defined(WM_W600) || defined(FOMU) || \
  defined(VEIN_SIM)
#  ifndef d_m3VerboseErrorMessages
#    define d_m3VerboseErrorMessages             0
#  endif
#  ifndef d_m3MaxConstantTableSize
#    define d_m3MaxConstantTableSize             64
#  endif
// vein-runner: on, so a program that would overflow the C stack traps instead. The budget is a
// ceiling that m3_NativeStackLimit cuts down to the stack the runner gave the program, less
// the margin, which leaves room for host calls and for instructions between two checks.
#  ifndef d_m3MaxNativeStack
#    define d_m3MaxNativeStack                   (1024 * 1024)
#  endif
// m3_NativeStackLimit takes a quarter of the stack where that is less: 7 KB of an ESP32's 28.
#  ifndef d_m3NativeStackMargin
#    define d_m3NativeStackMargin                (16 * 1024)
#  endif
#  ifndef d_m3CodePageAlignSize
#    define d_m3CodePageAlignSize                4096  // vein-runner: was 1024; fewer jumps between pages, 3 KB less for mcunet
#  endif
#  ifndef d_m3HasGasMetering
#    define d_m3HasGasMetering                   0
#  endif
#  ifndef d_m3HasMultiMemory
#    define d_m3HasMultiMemory                   0
#  endif
#  ifndef d_m3HasMemory64
#    define d_m3HasMemory64                      0
#  endif
#  ifndef d_m3HasTypedRefs
#    define d_m3HasTypedRefs                     0
#  endif
// vein-runner: half the RAM for compiled code, where a program has no PSRAM for it (m3_core.h). Without
// exceptions, which Blood does not use.
#  ifndef d_m3CompactCode
#    if defined(BOARD_HAS_PSRAM)
#      define d_m3CompactCode                    0
#    else
#      define d_m3CompactCode                    1
#    endif
#  endif
// The examples use up to 211 kinds of operations; a program with more than these is refused. They are
// numbered anew for each program, as there is one at a time.
#  ifndef d_m3MaxOpTable
#    define d_m3MaxOpTable                       384
#  endif
#  ifndef d_m3OneEnvironment
#    define d_m3OneEnvironment                   1
#  endif
#  if d_m3CompactCode && !defined(d_m3HasExceptionHandling)
#    define d_m3HasExceptionHandling             0
#  endif
#  ifndef d_m3HasAtomics
#    define d_m3HasAtomics                       0
#  endif
#  ifndef d_m3HasStackSwitching
#    define d_m3HasStackSwitching                0
#  endif
#endif

/*
 * Arch-specific defaults
 */

#if defined(__riscv) && (__riscv_xlen == 64)
#  ifndef d_m3Use32BitSlots
#    define d_m3Use32BitSlots                    0
#  endif
#elif defined(__aarch64__)
#  ifndef d_m3PreloadNextOp
#    define d_m3PreloadNextOp                    1
#  endif
#endif

#endif // m3_config_platforms_h
