#include <stddef.h>
#include "zxlib.h"

/*
 * Bounded user-space heap: a first-fit free list with block coalescing over a
 * static arena in the application's own .bss. No kernel memory is involved.
 * Payloads are 16-byte aligned; invalid or double frees are ignored.
 */

#define ZX_HEAP_SIZE (256u * 1024u)
#define HDR_SIZE     32u
#define HEAP_ALIGN   16u
#define HEAP_MAGIC   0x5A4E4F58u

typedef struct block {
    size_t size;          /* payload bytes */
    struct block *next;   /* next block in address order */
    unsigned free;
    unsigned magic;
    size_t reserved[2];   /* keep the payload 16-byte aligned */
} block_t;

static unsigned char g_heap[ZX_HEAP_SIZE] __attribute__((aligned(16)));
static block_t *g_first;
static size_t g_used;
static size_t g_peak;
static int g_ready;

static void heap_init(void)
{
    g_first = (block_t *)g_heap;
    g_first->size = ZX_HEAP_SIZE - HDR_SIZE;
    g_first->next = NULL;
    g_first->free = 1;
    g_first->magic = HEAP_MAGIC;
    g_used = 0;
    g_peak = 0;
    g_ready = 1;
}

void *malloc(size_t size)
{
    if (!g_ready) {
        heap_init();
    }
    if (size == 0 || size > ZX_HEAP_SIZE - HDR_SIZE) {
        return NULL;
    }
    size = (size + (HEAP_ALIGN - 1u)) & ~(size_t)(HEAP_ALIGN - 1u);
    if (size == 0) {
        return NULL;
    }
    for (block_t *b = g_first; b; b = b->next) {
        if (!b->free || b->size < size) {
            continue;
        }
        if (b->size >= size + HDR_SIZE + HEAP_ALIGN) {
            block_t *nb = (block_t *)((unsigned char *)b + HDR_SIZE + size);
            nb->size = b->size - size - HDR_SIZE;
            nb->next = b->next;
            nb->free = 1;
            nb->magic = HEAP_MAGIC;
            b->size = size;
            b->next = nb;
        }
        b->free = 0;
        g_used += b->size;
        if (g_used > g_peak) {
            g_peak = g_used;
        }
        return (unsigned char *)b + HDR_SIZE;
    }
    return NULL;
}

void free(void *ptr)
{
    if (ptr == NULL) {
        return;
    }
    block_t *b = (block_t *)((unsigned char *)ptr - HDR_SIZE);
    if (b->magic != HEAP_MAGIC || b->free) {
        return; /* invalid or double free */
    }
    b->free = 1;
    g_used -= b->size;

    while (b->next && b->next->free) {
        b->size += HDR_SIZE + b->next->size;
        b->next = b->next->next;
    }
    for (block_t *p = g_first; p && p != b; p = p->next) {
        if (p->next == b && p->free) {
            p->size += HDR_SIZE + b->size;
            p->next = b->next;
            break;
        }
    }
}

void *calloc(size_t count, size_t size)
{
    size_t total;
    if (__builtin_mul_overflow(count, size, &total)) {
        return NULL;
    }
    void *p = malloc(total);
    if (p) {
        memset(p, 0, total);
    }
    return p;
}

void *realloc(void *ptr, size_t size)
{
    if (ptr == NULL) {
        return malloc(size);
    }
    if (size == 0) {
        free(ptr);
        return NULL;
    }
    block_t *b = (block_t *)((unsigned char *)ptr - HDR_SIZE);
    if (b->magic != HEAP_MAGIC || b->free) {
        return NULL;
    }
    if (b->size >= size) {
        return ptr; /* shrink in place */
    }
    void *np = malloc(size);
    if (np == NULL) {
        return NULL;
    }
    memcpy(np, ptr, b->size);
    free(ptr);
    return np;
}

size_t zx_heap_used(void)
{
    if (!g_ready) {
        heap_init();
    }
    return g_used;
}

size_t zx_heap_peak(void)
{
    return g_peak;
}

size_t zx_heap_size(void)
{
    return ZX_HEAP_SIZE;
}
