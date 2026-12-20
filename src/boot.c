#include "efi.h"
#include "bootinfo.h"
#include "string.h"
#include <stdbool.h>

/*
 * UEFI boot phase.
 *
 * efi_entry() is the PE32+ entry point (subsystem 10, EFI application).  It
 * uses Boot Services to pick a linear framebuffer, grab the final memory map
 * and locate the ACPI RSDP, then calls ExitBootServices() and never returns to
 * the firmware.  From that point on ZENOX owns the machine.
 */

static boot_info_t g_boot;
static uint8_t g_mmap_buf[128 * 1024] __attribute__((aligned(16)));

static EFI_GUID g_gop_guid = {
    0x9042a9de, 0x23dc, 0x4a38,
    { 0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a }
};

static EFI_GUID g_acpi20_guid = {
    0x8868e871, 0xe4f1, 0x11d3,
    { 0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81 }
};

static EFI_GUID g_loaded_image_guid = {
    0x5b1b31a1, 0x9562, 0x11d2,
    { 0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b }
};

typedef struct {
    uint32_t           Revision;
    EFI_HANDLE         ParentHandle;
    EFI_SYSTEM_TABLE  *SystemTable;
    EFI_HANDLE         DeviceHandle;
    void              *FilePath;
    void              *Reserved;
    uint32_t           LoadOptionsSize;
    void              *LoadOptions;
    void              *ImageBase;
    uint64_t           ImageSize;
    EFI_MEMORY_TYPE    ImageCodeType;
    EFI_MEMORY_TYPE    ImageDataType;
    void              *Unload;
} EFI_LOADED_IMAGE_PROTOCOL;

static void efi_print_ascii(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *out, const char *s)
{
    CHAR16 buf[129];
    if (!out) {
        return;
    }
    while (*s) {
        UINTN n = 0;
        while (*s && n < 128) {
            buf[n++] = (CHAR16)(unsigned char)*s++;
        }
        buf[n] = 0;
        out->OutputString(out, buf);
    }
}

static void utf16_to_ascii(const CHAR16 *src, char *dst, size_t cap)
{
    size_t i = 0;
    if (src && cap > 0) {
        while (src[i] && i + 1 < cap) {
            dst[i] = src[i] < 0x80 ? (char)src[i] : '?';
            i++;
        }
    }
    if (cap > 0) {
        dst[i] = '\0';
    }
}

static const void *find_acpi_rsdp(EFI_SYSTEM_TABLE *st)
{
    for (UINTN i = 0; i < st->NumberOfTableEntries; i++) {
        EFI_CONFIGURATION_TABLE *ct = &st->ConfigurationTable[i];
        if (memcmp(&ct->VendorGuid, &g_acpi20_guid, sizeof(EFI_GUID)) == 0) {
            return ct->VendorTable;
        }
    }
    /* Be forgiving: any configuration table that starts with the RSDP signature. */
    for (UINTN i = 0; i < st->NumberOfTableEntries; i++) {
        const uint8_t *t = (const uint8_t *)st->ConfigurationTable[i].VendorTable;
        if (t && memcmp(t, "RSD PTR ", 8) == 0) {
            return t;
        }
    }
    return NULL;
}

static uint32_t mode_score(const EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info)
{
    if (info->PixelFormat != PixelRedGreenBlueReserved8BitPerColor &&
        info->PixelFormat != PixelBlueGreenRedReserved8BitPerColor &&
        info->PixelFormat != PixelBitMask) {
        return 0;
    }
    if (info->PixelFormat == PixelBitMask) {
        if (info->PixelInformation.RedMask == 0 ||
            info->PixelInformation.GreenMask == 0 ||
            info->PixelInformation.BlueMask == 0) {
            return 0;
        }
    }

    uint32_t w = info->HorizontalResolution;
    uint32_t h = info->VerticalResolution;
    if (w < 640 || h < 480 || w > 1920 || h > 1200) {
        return 0;
    }

    uint32_t score = 1000;
    if (w == 1280 && h == 720)       score += 500;
    else if (w == 1280 && h == 800)  score += 490;
    else if (w == 1024 && h == 768)  score += 480;
    else if (w == 1440 && h == 900)  score += 470;
    else if (w == 1600 && h == 900)  score += 460;
    else if (w == 1920 && h == 1080) score += 450;
    else if (w == 800 && h == 600)   score += 440;
    return score;
}

static bool setup_gop(EFI_SYSTEM_TABLE *st, zx_framebuffer_t *fb)
{
    EFI_BOOT_SERVICES *bs = st->BootServices;
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;

    if (EFI_ERROR(bs->LocateProtocol(&g_gop_guid, NULL, (void **)&gop)) || !gop) {
        return false;
    }

    uint32_t best_mode = 0xFFFFFFFFu;
    uint32_t best_score = 0;
    uint32_t max_mode = gop->Mode->MaxMode;

    for (uint32_t m = 0; m < max_mode; m++) {
        UINTN size = 0;
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = NULL;
        if (EFI_ERROR(gop->QueryMode(gop, m, &size, &info)) || !info) {
            continue;
        }
        uint32_t score = mode_score(info);
        if (score > best_score) {
            best_score = score;
            best_mode = m;
        }
        bs->FreePool(info);
    }

    if (best_mode == 0xFFFFFFFFu) {
        return false;
    }
    if (EFI_ERROR(gop->SetMode(gop, best_mode))) {
        return false;
    }

    EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE *mode = gop->Mode;
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = mode->Info;
    if (!info || mode->FrameBufferBase == 0) {
        return false;
    }

    memset(fb, 0, sizeof(*fb));
    fb->base = mode->FrameBufferBase;
    fb->size = mode->FrameBufferSize;
    fb->width = info->HorizontalResolution;
    fb->height = info->VerticalResolution;
    fb->stride = info->PixelsPerScanLine;

    switch (info->PixelFormat) {
    case PixelRedGreenBlueReserved8BitPerColor:
        fb->pixel_format = ZX_PIXEL_RGB;
        break;
    case PixelBlueGreenRedReserved8BitPerColor:
        fb->pixel_format = ZX_PIXEL_BGR;
        break;
    case PixelBitMask:
        fb->pixel_format = ZX_PIXEL_MASK;
        fb->red_mask = info->PixelInformation.RedMask;
        fb->green_mask = info->PixelInformation.GreenMask;
        fb->blue_mask = info->PixelInformation.BlueMask;
        break;
    default:
        return false;
    }
    fb->valid = 1;
    return true;
}

static EFI_STATUS EFIAPI run_boot_phase(EFI_HANDLE image_handle, EFI_SYSTEM_TABLE *st)
{
    EFI_BOOT_SERVICES *bs = st->BootServices;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *out = st->ConOut;

    memset(&g_boot, 0, sizeof(g_boot));
    g_boot.firmware_revision = st->Hdr.Revision;
    utf16_to_ascii(st->FirmwareVendor, g_boot.firmware_vendor, sizeof(g_boot.firmware_vendor));
    g_boot.acpi_rsdp = find_acpi_rsdp(st);

    EFI_LOADED_IMAGE_PROTOCOL *li = NULL;
    if (!EFI_ERROR(bs->HandleProtocol(image_handle, &g_loaded_image_guid, (void **)&li)) && li) {
        g_boot.image_base = (uint64_t)(uintptr_t)li->ImageBase;
        g_boot.image_size = li->ImageSize;
    }

    /* Hand the watchdog back to the firmware; we do not want a surprise reset. */
    bs->SetWatchdogTimer(0, 0, 0, NULL);

    if (!setup_gop(st, &g_boot.fb)) {
        efi_print_ascii(out, "ZENOX OS: no suitable 32-bpp linear framebuffer (GOP) was found.\r\n");
        efi_print_ascii(out, "Run QEMU with -vga std or boot on UEFI hardware with a GOP display.\r\n");
        bs->Stall(5000000);
        return EFI_UNSUPPORTED;
    }

    UINTN map_size = 0;
    UINTN map_key = 0;
    UINTN desc_size = 0;
    uint32_t desc_version = 0;
    EFI_STATUS status = EFI_ABORTED;

    for (int attempt = 0; attempt < 8; attempt++) {
        map_size = sizeof(g_mmap_buf);
        status = bs->GetMemoryMap(&map_size, (EFI_MEMORY_DESCRIPTOR *)g_mmap_buf,
                                  &map_key, &desc_size, &desc_version);
        if (EFI_ERROR(status)) {
            break;
        }
        status = bs->ExitBootServices(image_handle, map_key);
        if (!EFI_ERROR(status)) {
            break;
        }
        /* The map key went stale between the two calls; refresh it and retry. */
    }

    if (EFI_ERROR(status)) {
        efi_print_ascii(out, "ZENOX OS: ExitBootServices() failed.\r\n");
        bs->Stall(5000000);
        return status;
    }

    /* Boot Services are gone - only our own static data is guaranteed now. */
    g_boot.memmap.map = g_mmap_buf;
    g_boot.memmap.map_size = map_size;
    g_boot.memmap.desc_size = desc_size;
    g_boot.memmap.desc_version = desc_version;
    g_boot.memmap.map_key = map_key;

    zenox_entry(&g_boot);
}

EFI_STATUS EFIAPI efi_entry(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable)
{
    return run_boot_phase(ImageHandle, SystemTable);
}
