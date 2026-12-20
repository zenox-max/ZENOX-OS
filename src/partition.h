#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "block.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PART_MAX        8
#define PART_SCHEME_NONE 0
#define PART_SCHEME_MBR  1
#define PART_SCHEME_GPT  2

#define PART_OK           0
#define PART_ERR_IO       (-1)
#define PART_ERR_SIGNATURE (-2)
#define PART_ERR_CRC      (-3)
#define PART_ERR_RANGE    (-4)
#define PART_ERR_OVERLAP  (-5)
#define PART_ERR_MALFORMED (-6)
#define PART_ERR_NO_TABLE (-7)
#define PART_ERR_MEMORY   (-8)

/* Bounded view of one partition: translates partition-relative LBAs to the
 * parent device and refuses anything outside [start, start+count). */
typedef struct {
    block_device_t *parent;
    uint64_t start;
    uint64_t count;
} partition_view_t;

typedef struct {
    uint32_t index;
    uint32_t scheme;        /* PART_SCHEME_MBR or PART_SCHEME_GPT */
    uint8_t  type_guid[16];
    uint8_t  unique_guid[16];
    uint64_t start_lba;     /* absolute on the parent */
    uint64_t sector_count;
    uint64_t attributes;
    bool     bootable;
    bool     extended;      /* MBR extended container (unsupported) */
    uint8_t  mbr_type;
    partition_view_t view;
    block_device_t dev;     /* bounded child block device */
} partition_t;

typedef struct {
    uint32_t scheme;
    uint32_t count;         /* accepted partitions */
    partition_t parts[PART_MAX];
    bool gpt_primary_ok;
    bool gpt_backup_ok;
    bool gpt_inconsistent;
} partition_table_t;

/* Parses GPT (with protective MBR) or MBR from the parent device and fills
 * bounded partition devices. Returns PART_OK or a negative PART_ERR_*. */
int partition_scan(block_device_t *parent, partition_table_t *table);
const char *partition_error_name(int err);

/* Wraps a bounded [start, start+count) slice of a device as a child block
 * device (used by tests and by the table scanner). */
void partition_view_init(partition_t *part, block_device_t *parent,
                         uint64_t start, uint64_t count);

#ifdef __cplusplus
}
#endif
