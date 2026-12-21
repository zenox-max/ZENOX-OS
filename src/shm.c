#include "shm.h"
#include "memory.h"
#include "paging.h"
#include "io.h"
#include "string.h"

/*
 * Shared memory objects. All state changes run with interrupts disabled
 * (single CPU), so mapping, unmapping and release cannot interleave.
 */

typedef struct {
    bool     used;
    uint32_t generation;
    uint32_t pages;
    uint64_t phys;
    uint32_t refs;
    uint32_t creator_pid;
} shm_object_t;

typedef struct {
    bool     used;
    uint32_t slot;   /* object slot */
    uint32_t pid;    /* owning process */
    uint64_t pml4;
    uint64_t va;
    uint32_t pages;
} shm_mapping_t;

static shm_object_t g_objects[SHM_MAX_OBJECTS];
static shm_mapping_t g_maps[SHM_MAX_MAPPINGS];

void shm_init(void)
{
    memset(g_objects, 0, sizeof(g_objects));
    memset(g_maps, 0, sizeof(g_maps));
    for (uint32_t i = 0; i < SHM_MAX_OBJECTS; i++) {
        g_objects[i].generation = 1;
    }
}

static uint64_t make_handle(uint32_t slot, uint32_t generation)
{
    return ((uint64_t)generation << 32) | (uint64_t)slot;
}

static int find_object(uint64_t handle)
{
    const uint32_t slot = (uint32_t)(handle & 0xFFFFFFFFu);
    const uint32_t gen = (uint32_t)(handle >> 32);
    if (slot >= SHM_MAX_OBJECTS) {
        return -1;
    }
    const shm_object_t *o = &g_objects[slot];
    if (!o->used || o->generation != gen) {
        return -1; /* stale or foreign handle */
    }
    return (int)slot;
}

static int find_mapping(uint32_t pid, uint32_t slot)
{
    for (uint32_t i = 0; i < SHM_MAX_MAPPINGS; i++) {
        if (g_maps[i].used && g_maps[i].pid == pid && g_maps[i].slot == slot) {
            return (int)i;
        }
    }
    return -1;
}

static int alloc_mapping_slot(void)
{
    for (uint32_t i = 0; i < SHM_MAX_MAPPINGS; i++) {
        if (!g_maps[i].used) {
            return (int)i;
        }
    }
    return -1;
}

/* Drops one mapping: unmaps its pages, decrements the object and frees it
 * when it was the last one. */
static void release_mapping(int map_index)
{
    shm_mapping_t *m = &g_maps[map_index];
    if (!m->used) {
        return;
    }
    shm_object_t *o = &g_objects[m->slot];
    for (uint32_t i = 0; i < m->pages; i++) {
        (void)paging_unmap_in(m->pml4, m->va + (uint64_t)i * PAGE_SIZE, PAGE_SIZE);
    }
    m->used = false;
    if (o->refs > 0) {
        o->refs--;
    }
    if (o->refs == 0) {
        pmm_free_pages(o->phys, o->pages);
        /* Invalidate every old handle: the generation survives the reset and
         * is never zero (handle 0 is the "create" sentinel). */
        const uint32_t next_generation = o->generation + 1u;
        memset(o, 0, sizeof(*o));
        o->generation = next_generation;
    }
}

static int map_pages(shm_object_t *o, shm_mapping_t *m)
{
    for (uint32_t i = 0; i < m->pages; i++) {
        if (!paging_map_in(m->pml4, m->va + (uint64_t)i * PAGE_SIZE,
                           o->phys + (uint64_t)i * PAGE_SIZE, PAGE_SIZE,
                           PTE_WRITE | PTE_USER | PTE_NX)) {
            for (uint32_t k = 0; k < i; k++) {
                (void)paging_unmap_in(m->pml4, m->va + (uint64_t)k * PAGE_SIZE, PAGE_SIZE);
            }
            return SHM_ENOMEM;
        }
    }
    return SHM_OK;
}

static void fill_result(shm_result_t *out, uint64_t handle, uint64_t address,
                        uint64_t size, uint64_t refs)
{
    if (out != NULL) {
        out->handle = handle;
        out->address = address;
        out->size = size;
        out->refs = refs;
    }
}

int shm_create(uint64_t size, uint64_t pml4, uint32_t pid, shm_result_t *out)
{
    if (size == 0 || size > SHM_MAX_BYTES || pml4 == 0) {
        return SHM_EINVAL;
    }
    const uint32_t pages = (uint32_t)((size + PAGE_SIZE - 1u) / PAGE_SIZE);
    const uint64_t flags = irq_save();

    int slot = -1;
    for (uint32_t i = 0; i < SHM_MAX_OBJECTS; i++) {
        if (!g_objects[i].used) {
            slot = (int)i;
            break;
        }
    }
    const int map_index = alloc_mapping_slot();
    if (slot < 0 || map_index < 0) {
        irq_restore(flags);
        return SHM_EMFILE;
    }
    const uint64_t phys = pmm_alloc_pages(pages);
    if (phys == 0) {
        irq_restore(flags);
        return SHM_ENOMEM;
    }

    shm_object_t *o = &g_objects[slot];
    if (o->generation == 0) {
        o->generation = 1;
    }
    o->used = true;
    o->pages = pages;
    o->phys = phys;
    o->refs = 1;
    o->creator_pid = pid;

    shm_mapping_t *m = &g_maps[map_index];
    m->used = true;
    m->slot = (uint32_t)slot;
    m->pid = pid;
    m->pml4 = pml4;
    m->va = SHM_VA_BASE + (uint64_t)map_index * SHM_VA_STRIDE;
    m->pages = pages;

    const int rc = map_pages(o, m);
    if (rc != SHM_OK) {
        m->used = false;
        pmm_free_pages(phys, pages);
        o->generation++;
        memset(o, 0, sizeof(*o));
        irq_restore(flags);
        return rc;
    }
    const uint64_t handle = make_handle((uint32_t)slot, o->generation);
    fill_result(out, handle, m->va, (uint64_t)pages * PAGE_SIZE, o->refs);
    irq_restore(flags);
    return SHM_OK;
}

int shm_map(uint64_t handle, uint64_t pml4, uint32_t pid, shm_result_t *out)
{
    if (pml4 == 0) {
        return SHM_EINVAL;
    }
    const uint64_t flags = irq_save();
    const int slot = find_object(handle);
    if (slot < 0) {
        irq_restore(flags);
        return SHM_EBADF;
    }
    shm_object_t *o = &g_objects[slot];

    const int existing = find_mapping(pid, (uint32_t)slot);
    if (existing >= 0) {
        fill_result(out, handle, g_maps[existing].va, (uint64_t)o->pages * PAGE_SIZE, o->refs);
        irq_restore(flags);
        return SHM_OK; /* idempotent */
    }
    const int map_index = alloc_mapping_slot();
    if (map_index < 0) {
        irq_restore(flags);
        return SHM_EMFILE;
    }
    shm_mapping_t *m = &g_maps[map_index];
    m->used = true;
    m->slot = (uint32_t)slot;
    m->pid = pid;
    m->pml4 = pml4;
    m->va = SHM_VA_BASE + (uint64_t)map_index * SHM_VA_STRIDE;
    m->pages = o->pages;

    const int rc = map_pages(o, m);
    if (rc != SHM_OK) {
        m->used = false;
        irq_restore(flags);
        return rc;
    }
    o->refs++;
    fill_result(out, handle, m->va, (uint64_t)o->pages * PAGE_SIZE, o->refs);
    irq_restore(flags);
    return SHM_OK;
}

int shm_unmap(uint64_t handle, uint64_t pml4, uint32_t pid)
{
    (void)pml4;
    const uint64_t flags = irq_save();
    const int slot = find_object(handle);
    if (slot < 0) {
        irq_restore(flags);
        return SHM_EBADF;
    }
    const int map_index = find_mapping(pid, (uint32_t)slot);
    if (map_index < 0) {
        irq_restore(flags);
        return SHM_EBADF;
    }
    release_mapping(map_index);
    irq_restore(flags);
    return SHM_OK;
}

int shm_info(uint64_t handle, shm_result_t *out)
{
    const uint64_t flags = irq_save();
    const int slot = find_object(handle);
    if (slot < 0) {
        irq_restore(flags);
        return SHM_EBADF;
    }
    const shm_object_t *o = &g_objects[slot];
    fill_result(out, handle, 0, (uint64_t)o->pages * PAGE_SIZE, o->refs);
    irq_restore(flags);
    return SHM_OK;
}

void shm_release_process(uint32_t pid, uint64_t pml4)
{
    const uint64_t flags = irq_save();
    for (uint32_t i = 0; i < SHM_MAX_MAPPINGS; i++) {
        if (g_maps[i].used && g_maps[i].pid == pid && g_maps[i].pml4 == pml4) {
            release_mapping((int)i);
        }
    }
    irq_restore(flags);
}
