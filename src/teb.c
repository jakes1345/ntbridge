/*
 * Thread Environment Block / Process Environment Block.
 *
 * x64 Windows code finds its TEB through the GS segment base (gs:[0x30] is
 * the TEB's self pointer). Linux x86_64 userspace leaves GS free (glibc
 * uses FS), so we point GS at our own TEB with arch_prctl.
 *
 * SPDX-License-Identifier: MIT
 */
#include "ntbridge.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <asm/prctl.h>

#define TEB_SIZE          0x2000
#define TEB_STACK_BASE    0x08
#define TEB_STACK_LIMIT   0x10
#define TEB_SELF          0x30
#define TEB_CLIENT_PID    0x40
#define TEB_CLIENT_TID    0x48
#define TEB_TLS_POINTER   0x58
#define TEB_PEB           0x60
#define TEB_LAST_ERROR    0x68

#define PEB_IMAGE_BASE    0x10
#define PEB_PROCESS_HEAP  0x30

void *nt_peb;

void nt_init_peb(void *image_base)
{
    uint8_t *peb = calloc(1, 0x1000);
    *(void **)(peb + PEB_IMAGE_BASE)   = image_base;
    *(void **)(peb + PEB_PROCESS_HEAP) = (void *)1;  /* matches GetProcessHeap() */
    nt_peb = peb;
}

void *nt_create_teb(void)
{
    uint8_t *teb = calloc(1, TEB_SIZE);
    *(void **)(teb + TEB_SELF)       = teb;
    *(void **)(teb + TEB_PEB)        = nt_peb;
    *(uint64_t *)(teb + TEB_CLIENT_PID) = (uint64_t)getpid();
    *(uint64_t *)(teb + TEB_CLIENT_TID) = (uint64_t)gettid();
    return teb;
}

void nt_set_teb_stack(void *teb, void *base, void *limit)
{
    *(void **)((uint8_t *)teb + TEB_STACK_BASE)  = base;
    *(void **)((uint8_t *)teb + TEB_STACK_LIMIT) = limit;
}

void nt_set_gs(void *teb)
{
    if (syscall(SYS_arch_prctl, ARCH_SET_GS, teb) != 0) {
        perror("ntrun: arch_prctl(ARCH_SET_GS)");
        _exit(126);
    }
}

void *nt_current_teb(void)
{
    void *t;
    __asm__ volatile("mov %%gs:0x30, %0" : "=r"(t));
    return t;
}

DWORD nt_get_last_error(void)    { return *(DWORD *)((uint8_t *)nt_current_teb() + TEB_LAST_ERROR); }
void  nt_set_last_error(DWORD e) { *(DWORD *)((uint8_t *)nt_current_teb() + TEB_LAST_ERROR) = e; }

/* Give this thread its copy of the image's static TLS block, then run the
 * image's TLS callbacks (reason 1 = process attach, 2 = thread attach). */
void nt_tls_attach(void *teb, DWORD reason)
{
    struct nt_image *img = &nt_main_image;
    void **slots = calloc(64, sizeof(void *));
    *(void ***)((uint8_t *)teb + TEB_TLS_POINTER) = slots;
    if (!img->has_tls) return;

    size_t tsize = img->tls_end > img->tls_start ? img->tls_end - img->tls_start : 0;
    uint8_t *block = aligned_alloc(64, (tsize + img->tls_zerofill + 64 + 63) & ~(size_t)63);
    memset(block, 0, tsize + img->tls_zerofill + 64);
    if (tsize) memcpy(block, (void *)img->tls_start, tsize);
    slots[0] = block;
    if (reason == 1 && img->tls_index_va) *(uint32_t *)img->tls_index_va = 0;

    if (img->tls_callbacks_va) {
        typedef void (WINAPI *tls_cb)(void *, DWORD, void *);
        for (uint64_t *cb = (uint64_t *)img->tls_callbacks_va; *cb; cb++)
            ((tls_cb)*cb)(img->base, reason, NULL);
    }
}
