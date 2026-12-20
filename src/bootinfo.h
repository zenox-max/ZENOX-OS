#pragma once
#include <stdint.h>
#include <stddef.h>

/*
 * boot_info_t is filled in by the UEFI boot phase (boot.c) while Boot Services
 * are still available, and handed to the kernel proper (zenox_entry) right
 * after ExitBootServices().  Everything in here must therefore point to memory
 * that stays valid after boot services are gone (static .bss of the image or
 * EfiLoaderData allocations).
 */

typedef enum {
    ZX_PIXEL_RGB  = 0, /* 32-bpp, byte order R,G,B,X */
    ZX_PIXEL_BGR  = 1, /* 32-bpp, byte order B,G,R,X */
    ZX_PIXEL_MASK = 2  /* 32-bpp, channel positions given by masks */
} zx_pixel_format_t;

typedef struct {
    uint64_t base;          /* physical == virtual (no paging changes made)   */
    uint64_t size;
    uint32_t width;
    uint32_t height;
    uint32_t stride;        /* pixels per scan line                           */
    uint32_t pixel_format;  /* zx_pixel_format_t                              */
    uint32_t red_mask;
    uint32_t green_mask;
    uint32_t blue_mask;
    uint8_t  valid;
    uint8_t  reserved[7];
} zx_framebuffer_t;

typedef struct {
    const void *map;        /* EFI_MEMORY_DESCRIPTOR array                     */
    uint64_t    map_size;   /* bytes                                           */
    uint64_t    desc_size;  /* stride between descriptors                      */
    uint32_t    desc_version;
    uint64_t    map_key;
} zx_memmap_t;

typedef struct {
    zx_framebuffer_t fb;
    zx_memmap_t      memmap;
    const void      *acpi_rsdp;
    uint64_t         firmware_revision;
    char             firmware_vendor[64]; /* UTF-8, NUL terminated            */
    uint64_t         image_base;
    uint64_t         image_size;
} boot_info_t;

/* Implemented in kernel.c, entered by boot.c after ExitBootServices(). */
void zenox_entry(const boot_info_t *info) __attribute__((noreturn));
