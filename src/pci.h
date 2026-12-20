#pragma once
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PCI_VENDOR_VIRTIO          0x1AF4u
#define PCI_DEV_VIRTIO_BLK_LEGACY  0x1001u
#define PCI_DEV_VIRTIO_BLK_MODERN  0x1042u

#define PCI_MAX_DEVICES 32

typedef struct {
    uint8_t  bus;
    uint8_t  device;
    uint8_t  function;
    uint16_t vendor;
    uint16_t dev_id;
    uint8_t  class_code;
    uint8_t  subclass;
    uint8_t  prog_if;
    uint8_t  header_type;
    uint8_t  irq_line;
    uint8_t  irq_pin;
    uint64_t bar_addr[6];   /* decoded addresses (0 = not present) */
    bool     bar_is_io[6];
} pci_device_t;

/* Enumerate the PCI bus once at boot (legacy 0xCF8/0xCFC config space). */
void     pci_init(void);
uint32_t pci_count(void);
const pci_device_t *pci_get(uint32_t index);
const pci_device_t *pci_find(uint16_t vendor, uint16_t dev_id, uint32_t start_index);

uint32_t pci_config_read32(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset);
uint16_t pci_config_read16(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset);
uint8_t  pci_config_read8(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset);
void     pci_config_write32(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset, uint32_t value);

/* Enable memory decoding and bus mastering for the device. */
bool     pci_enable_device(const pci_device_t *dev);
/* Size of a BAR (works for 32-bit and 64-bit memory BARs and I/O BARs). */
uint64_t pci_bar_size(const pci_device_t *dev, uint8_t bar);
/* Identity-map a memory BAR read/write non-executable; returns its address. */
bool     pci_map_bar(const pci_device_t *dev, uint8_t bar, uint64_t *base_out);

/* Capability list traversal (returns 0xFF at the end). */
uint8_t  pci_cap_first(const pci_device_t *dev);
uint8_t  pci_cap_next(const pci_device_t *dev, uint8_t cap);
uint8_t  pci_cap_id(const pci_device_t *dev, uint8_t cap);

#ifdef __cplusplus
}
#endif
