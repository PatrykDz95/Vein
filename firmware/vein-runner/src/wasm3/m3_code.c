//
//  m3_code.c
//
//  Created by Steven Massey on 4/19/19.
//  Copyright © 2019 Steven Massey. All rights reserved.
//

#include <limits.h>
#include "m3_code.h"
#include "m3_env.h"

//---------------------------------------------------------------------------------------------------------------------------------

// vein-runner: on a plain ESP32 code pages go to the instruction RAM that is left, which nothing else
// can use: it takes only whole, aligned 32-bit reads and writes, and a code page sees no others
// (firmware/host-test/word_access.c checks that).
#if defined(ESP_PLATFORM)
#  include "sdkconfig.h"
#endif
#if defined(CONFIG_IDF_TARGET_ESP32)
#  include "esp_heap_caps.h"
#  include "esp_memory_utils.h"
static void* AllocCodePage (u32 i_size)
{
    u32* page = (u32*)heap_caps_malloc(i_size, MALLOC_CAP_32BIT | MALLOC_CAP_INTERNAL);
    if (page && !esp_ptr_in_iram(page)) {  // none left: from the heap, or PSRAM where there is some
        heap_caps_free(page);
        page = NULL;
    }
    if (!page) {
        return m3_Malloc("M3CodePage", i_size);
    }
    for (volatile u32* word = page; word < page + i_size / 4; word++) {
        *word = 0;
    }
    return page;
}
#elif defined(VEIN_CHECK_WORD_ACCESS)
extern void* AllocCodePage (u32 i_size);  // word_access.c
#else
#  define AllocCodePage(SIZE) m3_Malloc("M3CodePage", SIZE)
#endif


IM3CodePage NewCodePage (IM3Runtime i_runtime, u32 i_minNumLines)
{
    IM3CodePage page;

    // check multiplication overflow
    if (i_minNumLines > UINT_MAX / (sizeof(code_t) * d_m3LineUnits)) {
        return NULL;
    }
    i_minNumLines *= d_m3LineUnits;
    u32 pageSize = sizeof(M3CodePageHeader) + sizeof(code_t) * i_minNumLines;

    // check addition overflow
    if (pageSize < sizeof(M3CodePageHeader)) {
        return NULL;
    }

    pageSize = (pageSize + (d_m3CodePageAlignSize - 1)) & ~(d_m3CodePageAlignSize - 1); // align
    // check alignment overflow
    if (pageSize == 0) {
        return NULL;
    }

    page = (IM3CodePage)AllocCodePage(pageSize);
    // vein-runner: with little RAM left there may be no 4 KB in one piece, but smaller ones.
    if (not page and pageSize > 1024) {
        u32 least = (u32)(sizeof(M3CodePageHeader) + sizeof(code_t) * i_minNumLines + 1023) & ~1023u;
        if (least < pageSize) {
            pageSize = least;
            page = (IM3CodePage)AllocCodePage(pageSize);
        }
    }

    if (page) {
        page->info.sequence = ++i_runtime->newCodePageSequence;
        page->info.numLines = (pageSize - sizeof(M3CodePageHeader)) / sizeof(code_t);

#if d_m3RecordBacktraces
        u32 pageSizeBt     = sizeof(M3CodeMappingPage) + sizeof(M3CodeMapEntry) * page->info.numLines;
        page->info.mapping = (M3CodeMappingPage*)m3_Malloc("M3CodeMappingPage", pageSizeBt);

        if (page->info.mapping) {
            page->info.mapping->size     = 0;
            page->info.mapping->capacity = page->info.numLines;
        } else {
            m3_Free(page);
            return NULL;
        }
        page->info.mapping->basePC = GetPageStartPC(page);
#endif // d_m3RecordBacktraces

        m3log(runtime, "new page: %p; seq: %d; bytes: %d; lines: %d", GetPagePC(page), page->info.sequence, pageSize, page->info.numLines);
    }

    return page;
}


void FreeCodePages (IM3CodePage* io_list)
{
    IM3CodePage page = *io_list;

    while (page) {
        m3log(code, "free page: %d; %p; util: %3.1f%%", page->info.sequence, page, 100. * page->info.lineIndex / page->info.numLines);

        IM3CodePage next = page->info.next;
#if d_m3RecordBacktraces
        m3_Free(page->info.mapping);
#endif // d_m3RecordBacktraces
        m3_Free(page);
        page = next;
    }

    *io_list = NULL;
}


u32 NumFreeLines (IM3CodePage i_page)
{
    d_m3Assert(i_page->info.lineIndex <= i_page->info.numLines);

    return (i_page->info.numLines - i_page->info.lineIndex) / d_m3LineUnits;
}


#if d_m3CompactCode

// The operations in use, by number.
void*        m3_opTable [d_m3MaxOpTable];
static u32   numOps;

#  define d_m3SpareOps 8   // for op_Branch, op_Call, op_ReturnCall and op_CallRawFunction, asked for or not

static u32 FindOp (const void* i_operation)
{
    // Most of what a function uses it has used just before.
    static u16 lately [64];
    u16*       guess = &lately[((uintptr_t)i_operation >> 2) % 64];

    if (*guess < numOps and m3_opTable[*guess] == i_operation) {
        return *guess;
    }
    u32 i = 0;
    while (i < numOps and m3_opTable[i] != i_operation) {
        i++;
    }
    *guess = (u16)i;
    return i;
}

bool m3_CanNumber (const void* i_operation)
{
    return numOps < d_m3MaxOpTable - d_m3SpareOps or FindOp(i_operation) < numOps;
}

u16 m3_OpNumber (const void* i_operation)
{
    u32 i = FindOp(i_operation);
    if (i == numOps) {                                                  d_m3Assert (numOps < d_m3MaxOpTable);
        m3_opTable[numOps++] = (void*)i_operation;
    }
    return (u16)i;
}

void m3_ForgetOps (void)
{
    numOps = 0;
}

static void PutUnit (IM3CodePage i_page, u16 i_unit)
{                                                                       d_m3Assert (i_page->info.lineIndex+1 <= i_page->info.numLines);
    m3_Put16(&i_page->code[i_page->info.lineIndex++], i_unit);
}

void EmitWord_impl (IM3CodePage i_page, void* i_word)
{                                                                       d_m3Assert (i_page->info.lineIndex+d_m3PtrUnits <= i_page->info.numLines);
    m3_PutPtr(&i_page->code[i_page->info.lineIndex], i_word);
    i_page->info.lineIndex += d_m3PtrUnits;
}

void EmitOpWord (IM3CodePage i_page, const void* i_operation)
{
    PutUnit(i_page, m3_OpNumber(i_operation));
}

void EmitWord32 (IM3CodePage i_page, const u32 i_word)
{
    if (i_word < 0xFFFF) {
        PutUnit(i_page, (u16)i_word);
    } else {
        PutUnit(i_page, 0xFFFF);
        PutUnit(i_page, (u16)i_word);
        PutUnit(i_page, (u16)(i_word >> 16));
    }
}

void EmitWord64 (IM3CodePage i_page, const u64 i_word)
{
    for (u32 i = 0; i < 4; i++) {
        PutUnit(i_page, (u16)(i_word >> (16 * i)));
    }
}

#else

void EmitOpWord (IM3CodePage i_page, const void* i_operation)
{
    EmitWord_impl(i_page, (void*)i_operation);
}

void EmitWord_impl (IM3CodePage i_page, void* i_word)
{                                                                       d_m3Assert (i_page->info.lineIndex+1 <= i_page->info.numLines);
    i_page->code[i_page->info.lineIndex++] = i_word;
}

// vein-runner: word by word, where wasm3 had memcpy, which GCC calls as a function on the ESP32.
static inline void PutWords (code_t* o_at, const u32* i_words, u32 i_count)
{
    volatile u32* at = (volatile u32*)o_at;
    for (u32 i = 0; i < i_count; i++) {
        at[i] = i_words[i];
    }
}


void EmitWord32 (IM3CodePage i_page, const u32 i_word)
{                                                                       d_m3Assert (i_page->info.lineIndex+1 <= i_page->info.numLines);
    PutWords(&i_page->code[i_page->info.lineIndex++], &i_word, 1);
}

void EmitWord64 (IM3CodePage i_page, const u64 i_word)
{
#if M3_SIZEOF_PTR == 4
                                                                        d_m3Assert (i_page->info.lineIndex+2 <= i_page->info.numLines);
    PutWords(&i_page->code[i_page->info.lineIndex], (const u32*)&i_word, 2);
    i_page->info.lineIndex += 2;
#else
                                                                        d_m3Assert (i_page->info.lineIndex+1 <= i_page->info.numLines);
    PutWords(&i_page->code[i_page->info.lineIndex], (const u32*)&i_word, 2);
    i_page->info.lineIndex += 1;
#endif
}

#endif // d_m3CompactCode


#if d_m3RecordBacktraces
void EmitMappingEntry (IM3CodePage i_page, u32 i_moduleOffset)
{
    M3CodeMappingPage* page = i_page->info.mapping;
                                                                        d_m3Assert (page->size < page->capacity);

    M3CodeMapEntry* entry = &page->entries[page->size++];
    pc_t            pc    = GetPagePC(i_page);

    entry->pcOffset     = (u32)(pc - page->basePC);
    entry->moduleOffset = i_moduleOffset;
}
#endif // d_m3RecordBacktraces

pc_t GetPageStartPC (IM3CodePage i_page)
{
    return &i_page->code[0];
}


pc_t GetPagePC (IM3CodePage i_page)
{
    if (i_page) {
        return &i_page->code[i_page->info.lineIndex];
    } else {
        return NULL;
    }
}


void PushCodePage (IM3CodePage* i_list, IM3CodePage i_codePage)
{
    IM3CodePage next      = *i_list;
    i_codePage->info.next = next;
    *i_list               = i_codePage;
}


IM3CodePage PopCodePage (IM3CodePage* i_list)
{
    IM3CodePage page = *i_list;
    *i_list          = page->info.next;
    page->info.next  = NULL;

    return page;
}


u32 FindCodePageEnd (IM3CodePage i_list, IM3CodePage* o_end)
{
    u32 numPages = 0;
    *o_end       = NULL;

    while (i_list) {
        *o_end = i_list;
        ++numPages;
        i_list = i_list->info.next;
    }

    return numPages;
}


u32 CountCodePages (IM3CodePage i_list)
{
    IM3CodePage unused;
    return FindCodePageEnd(i_list, &unused);
}


IM3CodePage GetEndCodePage (IM3CodePage i_list)
{
    IM3CodePage end;
    FindCodePageEnd(i_list, &end);

    return end;
}

#if d_m3RecordBacktraces
bool ContainsPC (IM3CodePage i_page, pc_t i_pc)
{
    return GetPageStartPC(i_page) <= i_pc && i_pc < GetPagePC(i_page);
}


bool MapPCToOffset (IM3CodePage i_page, pc_t i_pc, u32* o_moduleOffset)
{
    M3CodeMappingPage* mapping = i_page->info.mapping;

    u32 pcOffset = (u32)(i_pc - mapping->basePC);

    u32 left  = 0;
    u32 right = mapping->size;

    while (left < right) {
        u32 mid = left + (right - left) / 2;

        if (mapping->entries[mid].pcOffset < pcOffset) {
            left = mid + 1;
        } else if (mapping->entries[mid].pcOffset > pcOffset) {
            right = mid;
        } else {
            *o_moduleOffset = mapping->entries[mid].moduleOffset;
            return true;
        }
    }

    // Getting here means left is now one more than the element we want.
    if (left > 0) {
        left--;
        *o_moduleOffset = mapping->entries[left].moduleOffset;
        return true;
    } else {
        return false;
    }
}
#endif // d_m3RecordBacktraces

//---------------------------------------------------------------------------------------------------------------------------------
