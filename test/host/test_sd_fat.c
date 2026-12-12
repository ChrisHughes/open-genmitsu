/*
  test_sd_fat.c — host unit test for the read-only FAT layer
  (drivers/sd_fat/sd_fat.c).

  sd_fat.c is PURE (no registers/GPIO/board deps; the disk is an injected read
  callback), so it compiles and runs on the host against RAM-disk images built
  here: a FAT16 volume with a 2-cluster file (exercises the cluster-chain walk),
  a FAT32 volume with a cluster-chained root directory, and a FAT12 volume
  (exercises the 12-bit FAT even/odd decode + FAT12 geometry detection).

  Part of open-genmitsu. GPLv3.
*/
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "sd_fat.h"

static int g_checks = 0, g_failed = 0;
#define CHECK(cond, msg) \
  do { g_checks++; if (!(cond)) { g_failed++; \
    printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); } } while (0)

/* ---- RAM disk model (malloc'd; a spec-valid FAT16 needs a ~2 MB image) ---- */
#define SECSZ 512
static uint8_t *g_img;
static uint32_t g_img_sectors;

static void ram_alloc(uint32_t sectors)
{
  free(g_img);
  g_img_sectors = sectors;
  g_img = (uint8_t *)calloc(sectors, SECSZ);
}

static int ram_read(uint32_t sector, uint8_t *buf, uint32_t count)
{
  if ((uint64_t)(sector + count) > g_img_sectors) { return -1; }
  memcpy(buf, g_img + (size_t)sector * SECSZ, (size_t)count * SECSZ);
  return 0;
}

static void p16(uint32_t off, uint32_t v) { g_img[off] = v & 0xFF; g_img[off+1] = (v >> 8) & 0xFF; }
static void p32(uint32_t off, uint32_t v)
{
  g_img[off] = v & 0xFF; g_img[off+1] = (v >> 8) & 0xFF;
  g_img[off+2] = (v >> 16) & 0xFF; g_img[off+3] = (v >> 24) & 0xFF;
}
static void boot_sig(void) { g_img[510] = 0x55; g_img[511] = 0xAA; }

/* Write an 8.3 directory entry at `off`. */
static void dirent(uint32_t off, const char name83[11], uint8_t attr,
                   uint32_t cluster, uint32_t size)
{
  memcpy(g_img + off, name83, 11);
  g_img[off + 11] = attr;
  g_img[off + 20] = cluster & 0xFF;          /* cluster low  (offset 0x14) */
  g_img[off + 21] = (cluster >> 16) & 0xFF;  /* cluster high (offset 0x15) */
  p32(off + 28, size);
}

/* Fill `len` bytes of file data starting at sector `start` with a pattern. */
static void write_pattern(uint32_t start_sector, uint32_t len)
{
  for (uint32_t i = 0; i < len; i++) {
    g_img[(size_t)start_sector * SECSZ + i] = (uint8_t)(i * 7 + 3);
  }
}
static uint8_t pattern_at(uint32_t i) { return (uint8_t)(i * 7 + 3); }

/* ---- FAT16 image ----
   A spec-valid FAT16 needs >= 4085 root clusters, so this is a ~2 MB image:
   bps=512 spc=1 reserved=1 nfat=2 rootent=65520 (root_dir = 4095 sectors)
   sectors_per_fat=16 total=4200.
   fat_begin=1 (FAT1 = sectors 1..16, FAT2 = 17..32),
   root_dir_begin = 1 + 2*16 = 33, root_dir_sectors = 4095, data_begin = 4128.
   root_clusters = 4095 >= 4085 -> FAT16.
   File TEST.TXT = 1000 B -> 2 clusters (spc=1): chain 2 -> 3 -> end.
   Cluster 2 = sector 4128, cluster 3 = sector 4129. */
#define F16_ROOT_SECTOR 33
#define F16_DATA_SECTOR 4128
static void build_fat16(void)
{
  ram_alloc(4200);
  p16(11, 512); g_img[13] = 1;            /* bps, spc */
  p16(14, 1);                            /* reserved */
  g_img[16] = 2;                          /* num_fats */
  p16(17, 65520);                         /* root_entry_count (-> 4095 root secs) */
  p16(19, 4200);                          /* total_sectors_16 */
  g_img[21] = 0xF8;                       /* media */
  p16(22, 16);                            /* sectors_per_fat_16 = 16 */
  boot_sig();
  /* FAT1 (sector 1): entry2 -> 3, entry3 -> 0xFFF8 (end). entry N at N*2. */
  p16(1 * SECSZ + 2 * 2, 3);              /* FAT[2] = 3 */
  p16(1 * SECSZ + 3 * 2, 0xFFF8);         /* FAT[3] = end */
  /* FAT2 (sector 17): mirror. */
  p16(17 * SECSZ + 2 * 2, 3);
  p16(17 * SECSZ + 3 * 2, 0xFFF8);
  /* Root dir (sector 33): "TEST   TXT", attr archive, cluster 2, size 1000. */
  static const char n16[11] = { 'T','E','S','T',' ',' ',' ',' ','T','X','T' };
  dirent(F16_ROOT_SECTOR * SECSZ, n16, 0x20, 2, 1000);
  g_img[F16_ROOT_SECTOR * SECSZ + 32] = 0x00;   /* end-of-dir marker */
  /* Data: cluster 2 = sector 4128, cluster 3 = sector 4129. */
  write_pattern(F16_DATA_SECTOR, 1000);
}

/* ---- FAT32 image ----
   bps=512 spc=4 reserved=32 nfat=2 rootent=0 spf32=8 rootclus=2 total32=128.
   fat_begin=32 data_begin=32+2*8=48. Root cluster 2 = sectors 48..51.
   File TEST.TXT = 1000 B -> 1 cluster (spc=4 -> 2048 B/cluster): cluster 3.
   Cluster 3 = sectors 52..55. */
#define F32_DATA_SECTOR 52
static void build_fat32(void)
{
  ram_alloc(128);
  p16(11, 512); g_img[13] = 4;            /* bps, spc */
  p16(14, 32);                            /* reserved */
  g_img[16] = 2;                          /* num_fats */
  p16(17, 0);                             /* root_entry_count = 0 */
  p16(19, 0);                             /* total_sectors_16 = 0 */
  g_img[21] = 0xF8;
  p16(22, 0);                             /* sectors_per_fat_16 = 0 */
  p32(32, 128);                           /* total_sectors_32 */
  p32(36, 8);                             /* sectors_per_fat_32 */
  p32(44, 2);                             /* root_cluster */
  boot_sig();
  /* FAT32 (sector 32): entry N at N*4 (masked 0x0FFFFFFF).
     FAT[2] (root) -> end (0x0FFFFFF8); FAT[3] (file) -> end. */
  p32(32 * SECSZ + 2 * 4, 0x0FFFFFF8);
  p32(32 * SECSZ + 3 * 4, 0x0FFFFFF8);
  /* Root dir = cluster 2 = sector 48: "TEST   TXT", cluster 3, size 1000. */
  static const char n32[11] = { 'T','E','S','T',' ',' ',' ',' ','T','X','T' };
  dirent(48 * SECSZ, n32, 0x20, 3, 1000);
  g_img[48 * SECSZ + 32] = 0x00;
  /* Data: cluster 3 = sector 52. */
  write_pattern(F32_DATA_SECTOR, 1000);
}

/* ---- FAT12 image ----
   bps=512 spc=1 reserved=1 nfat=2 rootent=16 spf=1 total=16.
   fat_begin=1 root_dir_begin=3 root_dir_sectors=1 data_begin=4.
   File HI.TXT = 100 B -> 1 cluster: chain 2 -> end. Cluster 2 = sector 4.
   FAT12 entry2 (even, offset 3) = 0xFF8 (end). */
#define F12_ROOT_SECTOR 3
#define F12_DATA_SECTOR 4
static void build_fat12_at(uint32_t b)
{
  ram_alloc(b + 16);
  uint32_t v = b * SECSZ;                   /* volume base byte offset */
  p16(v + 11, 512); g_img[v + 13] = 1;      /* bps, spc */
  p16(v + 14, 1);                           /* reserved */
  g_img[v + 16] = 2;                        /* num_fats */
  p16(v + 17, 16);                          /* root_entry_count */
  p16(v + 19, 16);                          /* total_sectors_16 */
  g_img[v + 21] = 0xF8;                     /* media */
  p16(v + 22, 1);                           /* sectors_per_fat_16 */
  g_img[v + 510] = 0x55; g_img[v + 511] = 0xAA;   /* volume boot sig */
  /* FAT12: entry 2 at byte offset 3 in FAT1 (volume sector b+1). Even entry decodes
     as (buf[3] | buf[4]<<8) & 0xFFF; we want the end marker 0xFF8, so
     buf[3]=0xF8 and buf[4]=0x0F -> (0xF8 | 0x0F00) & 0xFFF = 0xFF8 (>= 0xFF8). */
  g_img[(b + 1) * SECSZ + 3] = 0xF8;
  g_img[(b + 1) * SECSZ + 4] = 0x0F;
  /* FAT2 mirror (volume sector b+2). */
  g_img[(b + 2) * SECSZ + 3] = 0xF8;
  g_img[(b + 2) * SECSZ + 4] = 0x0F;
  static const char n12[11] = { 'H','I',' ',' ',' ',' ',' ',' ','T','X','T' };
  dirent((b + F12_ROOT_SECTOR) * SECSZ, n12, 0x20, 2, 100);   /* root dir */
  g_img[(b + F12_ROOT_SECTOR) * SECSZ + 32] = 0x00;
  write_pattern(b + F12_DATA_SECTOR, 100);                    /* data */
}
static void build_fat12(void) { build_fat12_at(0); }

/* ---- MBR + FAT12 image (partitioned card = the real-world case) ----
   Sector 0 is an MBR with one FAT12 partition starting at LBA 1; the FAT12
   volume itself sits at LBA 1. Mirrors how a real SD card is laid out, and
   proves sdfat_mount walks the partition table AND shifts the partition-relative
   BPB offsets (fat_begin/data_begin/root_dir_begin) to absolute sectors. */
#define MBR_PART_LBA 1u
static void build_mbr_fat12(void)
{
  build_fat12_at(MBR_PART_LBA);          /* volume at LBA 1; image = 1 + 16 sectors */
  /* MBR partition entry #0 at byte 446; sdfat_mount scans by type, not boot flag.
     CHS fields (bytes 1-3, 5-7) are ignored by LBA readers: left zero (calloc). */
  g_img[446 + 4] = 0x01;                 /* partition type = FAT12 */
  p32(446 + 8,  MBR_PART_LBA);           /* LBA start = 1 */
  p32(446 + 12, 16);                     /* size = 16 sectors */
  g_img[510] = 0x55; g_img[511] = 0xAA;  /* MBR boot signature */
}

/* ---- list callback that records names ---- */
#define MAX_FILES 16
static char g_names[MAX_FILES][13];
static uint32_t g_sizes[MAX_FILES];
static int g_nfiles;
static int record_cb(const char *name, uint32_t size, void *user)
{
  (void)user;
  if (g_nfiles < MAX_FILES) {
    snprintf(g_names[g_nfiles], sizeof(g_names[0]), "%s", name);
    g_sizes[g_nfiles] = size;
    g_nfiles++;
  }
  return 0;
}
static void reset_list(void) { g_nfiles = 0; memset(g_names, 0, sizeof(g_names)); }

/* Read a whole file into `out` and verify the write_pattern bytes. */
static int verify_file(const sdfat_t *fs, const char *name, uint32_t len)
{
  sdfat_file_t fh;
  if (sdfat_open(fs, name, &fh) != 0) { return -1; }
  CHECK(fh.size == len, "open: size matches");
  uint8_t buf[2048];
  int n = sdfat_read(fs, &fh, buf, len);
  CHECK(n == (int)len, "read: full length");
  for (uint32_t i = 0; i < (uint32_t)n; i++) {
    if (buf[i] != pattern_at(i)) { return -2; }
  }
  return 0;
}

int main(void)
{
  sdfat_t fs;

  /* ---- FAT16 ---- */
  build_fat16();
  CHECK(sdfat_mount(&fs, ram_read) == 0, "FAT16: mount ok");
  CHECK(fs.fat_type == SDFAT_FAT16, "FAT16: type detected");
  CHECK(fs.sector_size == 512, "FAT16: sector size");
  CHECK(fs.data_begin == 4128, "FAT16: data_begin = 4128");
  CHECK(fs.total_sectors == 4200, "FAT16: total sectors");
  reset_list();
  CHECK(sdfat_list_root(&fs, record_cb, NULL) == 0, "FAT16: list ok");
  CHECK(g_nfiles == 1, "FAT16: one file");
  CHECK(strcmp(g_names[0], "TEST.TXT") == 0, "FAT16: name TEST.TXT");
  CHECK(g_sizes[0] == 1000, "FAT16: size 1000");
  CHECK(verify_file(&fs, "TEST.TXT", 1000) == 0, "FAT16: read 2-cluster file");
  CHECK(verify_file(&fs, "test.txt", 1000) == 0, "FAT16: case-insensitive open");
  CHECK(sdfat_open(&fs, "NOPE", &(sdfat_file_t){0}) == -1, "FAT16: missing file -> -1");

  /* ---- FAT32 ---- */
  build_fat32();
  CHECK(sdfat_mount(&fs, ram_read) == 0, "FAT32: mount ok");
  CHECK(fs.fat_type == SDFAT_FAT32, "FAT32: type detected");
  CHECK(fs.root_cluster == 2, "FAT32: root cluster");
  CHECK(fs.data_begin == 48, "FAT32: data_begin = 48");
  reset_list();
  CHECK(sdfat_list_root(&fs, record_cb, NULL) == 0, "FAT32: list ok");
  CHECK(g_nfiles == 1, "FAT32: one file");
  CHECK(strcmp(g_names[0], "TEST.TXT") == 0, "FAT32: name TEST.TXT");
  CHECK(verify_file(&fs, "TEST.TXT", 1000) == 0, "FAT32: read file via root chain");

  /* ---- FAT12 ---- */
  build_fat12();
  CHECK(sdfat_mount(&fs, ram_read) == 0, "FAT12: mount ok");
  CHECK(fs.fat_type == SDFAT_FAT12, "FAT12: type detected");
  reset_list();
  CHECK(sdfat_list_root(&fs, record_cb, NULL) == 0, "FAT12: list ok");
  CHECK(g_nfiles == 1, "FAT12: one file");
  CHECK(strcmp(g_names[0], "HI.TXT") == 0, "FAT12: name HI.TXT");
  CHECK(verify_file(&fs, "HI.TXT", 100) == 0, "FAT12: read 12-bit-FAT file");

  /* ---- MBR-partitioned FAT12 (the real-world card layout) ---- */
  build_mbr_fat12();
  CHECK(sdfat_mount(&fs, ram_read) == 0, "MBR: mount ok");
  CHECK(fs.fat_type == SDFAT_FAT12, "MBR: type detected");
  CHECK(fs.data_begin == MBR_PART_LBA + 4, "MBR: data_begin shifted to absolute");
  reset_list();
  CHECK(sdfat_list_root(&fs, record_cb, NULL) == 0, "MBR: list ok");
  CHECK(g_nfiles == 1, "MBR: one file");
  CHECK(strcmp(g_names[0], "HI.TXT") == 0, "MBR: name HI.TXT");
  CHECK(verify_file(&fs, "HI.TXT", 100) == 0, "MBR: read file via partition");

  /* ---- bad image ---- */
  ram_alloc(16);
  CHECK(sdfat_mount(&fs, ram_read) == -2, "no boot signature -> -2");

  free(g_img);
  printf("sd_fat: %d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}