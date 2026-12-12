/*
  sd_fat.h — minimal READ-ONLY FAT12/16/32 (mount + root enumeration + linear
  file read) for open-genmitsu.

  Design constraints (owner 2026-12-10: bare-metal minimalist, no large libs):
   - PURE logic: zero register / GPIO / board dependencies. The physical disk is
     an injected `sdfat_read_fn` callback, so the whole layer runs on the host
     against a RAM disk (test/host/test_sd_fat.c) and on target against sd_gd32.
   - Read-only. No write path (the stock app never writes SD — spec 17 §4; the
     rebuild keeps that boundary — spec 10 §4-item-9).
   - Root directory + 8.3 names only. No subdirectory traversal, no long file
     names (LFN entries are skipped), no mkdir/unlink. Enough for "enumerate the
     card" + "read a file to run". Subdirs/LFN are a later increment.
   - Sequential file reads only (the $RUN / SD-run access pattern).

  Part of open-genmitsu. GPLv3.
*/
#ifndef SD_FAT_H
#define SD_FAT_H

#include <stdint.h>
#include <stddef.h>

#define SDFAT_FAT12 12
#define SDFAT_FAT16 16
#define SDFAT_FAT32 32

/* Disk read callback: read `count` consecutive sectors (each `sector_size`
   bytes, fixed at mount) starting at logical sector `sector` into `buf`.
   Returns 0 on success, non-zero on failure. */
typedef int (*sdfat_read_fn)(uint32_t sector, uint8_t *buf, uint32_t count);

typedef struct {
  uint32_t sector_size;        /* bytes per sector (SD: 512)              */
  uint8_t  sectors_per_cluster;
  uint16_t reserved_sectors;
  uint8_t  num_fats;
  uint16_t root_entry_count;   /* FAT12/16 (0 for FAT32)                  */
  uint32_t sectors_per_fat;    /* FAT12/16                                */
  uint32_t total_sectors;      /* partition size in sectors (capacity)    */
  uint32_t root_cluster;       /* FAT32 root-dir start cluster            */
  uint32_t fat_begin;          /* first FAT sector                        */
  uint32_t data_begin;         /* first data sector (cluster 2)           */
  uint32_t root_dir_begin;     /* FAT12/16 root-dir first sector          */
  uint32_t root_dir_sectors;   /* FAT12/16 root-dir size in sectors       */
  uint8_t  fat_type;           /* SDFAT_FAT12 / 16 / 32                   */
  int      mounted;
  sdfat_read_fn read;
} sdfat_t;

/* Open-file handle (caller-allocated; one file at a time is plenty). */
typedef struct {
  uint32_t cluster;      /* first cluster of the file          */
  uint32_t size;         /* file size in bytes                 */
  uint32_t pos;          /* current read offset                */
  uint32_t cur_cluster;  /* chain-walk state (0 = uninitialised)*/
  uint32_t cur_ordinal;  /* chain position of cur_cluster (0-based) */
} sdfat_file_t;

/* Mount the volume in `fs` using `read`. Returns 0 on success, negative on
   failure (no boot signature / bad BPB / unsupported geometry). */
int sdfat_mount(sdfat_t *fs, sdfat_read_fn read);

/* Enumerate root-directory files. `cb` is called per visible file with a
   NUL-terminated "NAME.EXT" (8.3, trailing spaces trimmed); return non-zero
   from `cb` to stop early. Returns 0 on success, negative on error. */
int sdfat_list_root(const sdfat_t *fs,
                    int (*cb)(const char *name, uint32_t size, void *user),
                    void *user);

/* Open a root-directory file by 8.3 name (case-insensitive). Returns 0 and
   fills `fh` on success, -1 if not found. */
int sdfat_open(const sdfat_t *fs, const char *name, sdfat_file_t *fh);

/* Read up to `len` bytes from `fh` into `buf` (sequential). Returns the number
   of bytes read (<= len; 0 at EOF), negative on error. */
int sdfat_read(const sdfat_t *fs, sdfat_file_t *fh, uint8_t *buf, uint32_t len);

#endif /* SD_FAT_H */