//
//  m3_host_none.h
//
//  The implementation of m3_host.h for a system with neither a POSIX nor a Win32
//  face: a bare-metal target, an RTOS, or anything else. Most of the ports under
//  platforms/ land here.
//
//  There is no address space to reserve and no stack to measure, and "cannot say" is
//  a supported answer to both, so a build gets those for nothing. A file is the one
//  thing it still does, by reading it - which is the whole of what such a system can
//  do, and costs it stdio.
//
//  A header rather than a translation unit of its own, and included by m3_core.c
//  alone: a new .c would have to be added to every source list that names them one by
//  one, and most of those are in build scripts outside this repository.
//

#ifndef m3_host_none_h
#define m3_host_none_h

#include "m3_core.h"
#include "m3_host.h"

// vein-runner: the embedder runs Wasm on a stack it allocated and says where that stack's low
// end is (vein_host_set_stack), so d_m3MaxNativeStack can trap before the stack runs out.
// NULL, as before, when nobody has said.
void* volatile m3_hostStackBase = NULL;

void* m3_HostStackBase (void)
{
    return m3_hostStackBase;
}

void m3_HostInstallInterruptHandler (IM3Runtime io_runtime)
{
    (void)io_runtime;
}

void m3_HostRemoveInterruptHandler (void)
{
}

// Plenty of these systems have no idea what time it is
u64 m3_HostTimeMs (void)
{
    return 0;
}

void m3_HostSleepNs (u64 i_ns)
{
    (void)i_ns;
}

// No mmap here, so the module's bytes are read directly onto the heap
bool m3_HostMapFile (const char* i_path, size_t i_maxBytes, M3HostFile* o_file)
{
    return m3_HostReadFile(i_path, i_maxBytes, o_file);
}

void m3_HostUnmapFile (M3HostFile* io_file)
{
    m3_Free(io_file->data);

    io_file->size = 0;
    io_file->handle = d_m3HostNoHandle;
    io_file->mapped = false;
}

// Standard C leaves it to the system whether rename replaces a file that
// exists, so the target goes first. Two steps: in between, there is no i_to.
bool m3_HostReplaceFile (const char* i_from, const char* i_to)
{
    remove(i_to);
    return rename(i_from, i_to) == 0;
}

#if d_m3GuardedMemory
#  error "d_m3GuardedMemory needs a system that can reserve address space; this one has none"
#endif

#endif // m3_host_none_h
