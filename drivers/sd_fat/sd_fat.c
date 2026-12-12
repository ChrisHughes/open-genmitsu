/*
  sd_fat.c — minimal read-only FAT12/16/32. See sd_fat.h.

  BPB field offsets per the FAT spec (Microsoft FAT32 spec / Ralf Brown's
  Interrupt List), cross-checked against the vendor's bootloader FAT driver
  (spec 17 §3: fs_type field, next-cluster walk, 8.3 case-insensitive match).
  All multi-byte reads are little-endian. sector_size is fixed at mount (SD is
  always 512), so a single 512-byte staging buffer suffices for sector reads.

  Part of open-genmitsu. GPLv3.
*/
#include "sd_fat.h"
#include <string.h>

#define SDFAT_SEC_BUF 512u

static uint32_t rd_u16(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
static uint32_t rd_u32(const uint8_t *p)
{
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Logical cluster (>= 2) -> first disk sector of that cluster. */
static uint32_t cluster_sector(const sdfat_t *fs, uint32_t cluster)
{
  return fs->data_begin + (cluster - 2u) * (uint32_t)fs->sectors_per_cluster;
}

/* End-of-chain threshold for the FAT type. */
static uint32_t fat_end_marker(const sdfat_t *fs)
{
  return (fs->fat_type == SDFAT_FAT32) ? 0x0FFFFFF8u : 0x0FF8u;
}

static int fat_is_end(const sdfat_t *fs, uint32_t val)
{
  return val >= fat_end_marker(fs);
}

/* Read the FAT entry for `cluster` (next cluster in the chain). */
static uint32_t fat_get(const sdfat_t *fs, uint32_t cluster)
{
  uint8_t sec[SDFAT_SEC_BUF];
  uint32_t offset, sect, off, val = 0;

  switch (fs->fat_type) {
  case SDFAT_FAT12: {
    offset = cluster + (cluster / 2u);              /* cluster * 3 / 2 */
    sect = fs->fat_begin + offset / fs->sector_size;
    off = offset % fs->sector_size;
    if (fs->read(sect, sec, 1)) { return 0xFFFFFFFFu; }
    if (off + 1u < fs->sector_size) {
      val = (uint32_t)sec[off] | ((uint32_t)sec[off + 1u] << 8);
    } else {
      /* The 2 bytes straddle a sector boundary. */
      val = (uint32_t)sec[off];
      if (fs->read(sect + 1u, sec, 1)) { return 0xFFFFFFFFu; }
      val |= (uint32_t)sec[0] << 16;
    }
    val = (cluster & 1u) ? (val >> 4) : (val & 0x0FFFu);
    break;
  }
  case SDFAT_FAT16: {
    offset = cluster * 2u;
    sect = fs->fat_begin + offset / fs->sector_size;
    off = offset % fs->sector_size;
    if (fs->read(sect, sec, 1)) { return 0xFFFFFFFFu; }
    val = (uint32_t)sec[off] | ((uint32_t)sec[off + 1u] << 8);
    break;
  }
  case SDFAT_FAT32: {
    offset = cluster * 4u;
    sect = fs->fat_begin + offset / fs->sector_size;
    off = offset % fs->sector_size;
    if (fs->read(sect, sec, 1)) { return 0xFFFFFFFFu; }
    val = rd_u32(sec + off) & 0x0FFFFFFFu;
    break;
  }
  default:
    return 0xFFFFFFFFu;
  }
  return val;
}

/* Is `n` a power of two (and nonzero)? */
static int is_pow2(uint32_t n) { return n != 0u && (n & (n - 1u)) == 0u; }

/* Parse + validate a FAT BPB from `sec` into `fs`. Returns 0 on success, -3 if
   the BPB is unusable (bad bytes-per-sector / sectors-per-cluster / num-FATs).
   Offsets per the FAT spec; multi-byte fields little-endian. Pure (parses the
   already-read buffer; issues no disk reads). */
static int parse_bpb(sdfat_t *fs, const uint8_t *sec)
{
  uint32_t sector_size        = rd_u16(sec + 11);
  uint32_t sectors_per_cluster = sec[13];
  uint32_t reserved_sectors   = rd_u16(sec + 14);
  uint32_t num_fats           = sec[16];
  uint32_t root_entry_count   = rd_u16(sec + 17);
  uint32_t total_sectors_16   = rd_u16(sec + 19);
  uint32_t sectors_per_fat_16 = rd_u16(sec + 22);
  uint32_t total_sectors_32   = rd_u32(sec + 32);
  uint32_t sectors_per_fat_32 = rd_u32(sec + 36);
  uint32_t root_cluster       = rd_u32(sec + 44);

  if (!is_pow2(sector_size) || sector_size > SDFAT_SEC_BUF) { return -3; }
  if (!is_pow2(sectors_per_cluster)) { return -3; }
  if (num_fats == 0u || num_fats > 2u) { return -3; }

  fs->sector_size         = sector_size;
  fs->sectors_per_cluster = (uint8_t)sectors_per_cluster;
  fs->reserved_sectors    = (uint16_t)reserved_sectors;
  fs->num_fats            = (uint8_t)num_fats;
  fs->root_entry_count    = (uint16_t)root_entry_count;
  fs->fat_begin           = reserved_sectors;

  if (sectors_per_fat_32 != 0u && root_entry_count == 0u) {
    /* FAT32: root directory is a cluster chain; no fixed root region. */
    fs->fat_type          = SDFAT_FAT32;
    fs->sectors_per_fat   = sectors_per_fat_32;
    fs->root_cluster      = root_cluster;
    fs->data_begin        = reserved_sectors + num_fats * sectors_per_fat_32;
    fs->root_dir_begin    = 0u;
    fs->root_dir_sectors  = 0u;
  } else {
    /* FAT12 / FAT16: fixed-size root directory region after the FATs. */
    uint32_t root_dir_sectors =
        (root_entry_count * 32u + sector_size - 1u) / sector_size;
    fs->fat_type         = SDFAT_FAT16;               /* refined below */
    fs->sectors_per_fat  = sectors_per_fat_16;
    fs->root_dir_begin   = reserved_sectors + num_fats * sectors_per_fat_16;
    fs->root_dir_sectors = root_dir_sectors;
    fs->data_begin       = fs->root_dir_begin + root_dir_sectors;
    uint32_t root_clusters = root_dir_sectors / sectors_per_cluster;
    fs->fat_type = (root_clusters < 4085u) ? SDFAT_FAT12 : SDFAT_FAT16;
  }

  fs->total_sectors = total_sectors_16 ? total_sectors_16 : total_sectors_32;
  fs->mounted = 1;
  return 0;
}

/* LBA start of the first FAT-type partition in an MBR (table at 446..509), or 0
   if sector 0 holds no FAT partition. FAT types: 0x01 FAT12, 0x04/0x06 FAT16,
   0x0B/0x0C FAT32, 0x0E FAT16 (LBA, CHS geometry). */
static uint32_t mbr_fat_partition_lba(const uint8_t *sec)
{
  for (int i = 0; i < 4; i++) {
    const uint8_t *e = sec + 446u + (uint32_t)i * 16u;
    uint8_t type = e[4];
    int is_fat = (type == 0x01u || type == 0x04u || type == 0x06u ||
                  type == 0x0Bu || type == 0x0Cu || type == 0x0Eu);
    if (!is_fat) { continue; }
    uint32_t lba = rd_u32(e + 8u);
    if (lba != 0u) { return lba; }
  }
  return 0u;
}

int sdfat_mount(sdfat_t *fs, sdfat_read_fn read)
{
  uint8_t sec[SDFAT_SEC_BUF];
  memset(fs, 0, sizeof(*fs));
  fs->read = read;

  if (read(0, sec, 1)) { return -1; }                    /* disk read error   */
  if (sec[510] != 0x55u || sec[511] != 0xAAu) { return -2; } /* no boot sig   */

  /* Super-floppy layout: sector 0 *is* the FAT boot sector. */
  if (parse_bpb(fs, sec) == 0) { return 0; }

  /* Otherwise sector 0 is almost certainly an MBR: locate the first FAT
     partition and mount the boot sector at its LBA start. Real cards are
     essentially always MBR-partitioned (the vendor bootloader walks the same
     table); a super-floppy BPB and an MBR are distinguished by parse_bpb. */
  uint32_t part_lba = mbr_fat_partition_lba(sec);
  if (part_lba == 0u) { return -3; }   /* no usable BPB and no FAT partition */
  if (read(part_lba, sec, 1)) { return -1; }
  int rc = parse_bpb(fs, sec);
  if (rc == 0) {
    /* The partition does not start at LBA 0: the BPB region offsets are
       partition-relative, so shift the absolute-sector fields by part_lba so
       FAT / cluster / root-dir reads land in the right physical sectors. */
    fs->fat_begin      += part_lba;
    fs->data_begin     += part_lba;
    fs->root_dir_begin += part_lba;
  }
  return rc;
}

/* Visit callback: return 0 to continue the walk, 1 to stop. */
typedef int (*sdfat_visit_fn)(const uint8_t *entry, void *user);

/* Walk the root directory (FAT12/16 fixed region, or the FAT32 root-cluster
   chain), calling `visit` for every 32-byte entry slot. Stops when `visit`
   returns 1 or the directory ends (name[0] == 0x00). Returns 0, or negative on
   a disk error. */
static int sdfat_walk_root(const sdfat_t *fs, sdfat_visit_fn visit, void *user)
{
  uint8_t sec[SDFAT_SEC_BUF];
  uint32_t entries_per_sec = fs->sector_size / 32u;

  if (fs->fat_type == SDFAT_FAT32) {
    uint32_t cluster = fs->root_cluster;
    while (cluster >= 2u && !fat_is_end(fs, cluster)) {
      uint32_t base = cluster_sector(fs, cluster);
      for (uint32_t s = 0; s < fs->sectors_per_cluster; s++) {
        if (fs->read(base + s, sec, 1)) { return -1; }
        for (uint32_t e = 0; e < entries_per_sec; e++) {
          if (visit(sec + e * 32u, user)) { return 0; }
          if (sec[e * 32u] == 0x00u) { return 0; }   /* end of directory */
        }
      }
      cluster = fat_get(fs, cluster);
    }
    return 0;
  }

  /* FAT12/16: contiguous root region. */
  for (uint32_t s = 0; s < fs->root_dir_sectors; s++) {
    if (fs->read(fs->root_dir_begin + s, sec, 1)) { return -1; }
    for (uint32_t e = 0; e < entries_per_sec; e++) {
      if (visit(sec + e * 32u, user)) { return 0; }
      if (sec[e * 32u] == 0x00u) { return 0; }
    }
  }
  return 0;
}

/* Is this entry a visible regular file (not LFN / volume / dir / hidden / sys)? */
static int entry_is_file(const uint8_t *e)
{
  uint8_t attr = e[11];
  if (e[0] == 0x00u || e[0] == 0xE5u) { return 0; }  /* end / deleted */
  if (attr & 0x08u) { return 0; }                     /* volume label  */
  if (attr & 0x10u) { return 0; }                     /* directory     */
  if ((attr & 0x0Fu) == 0x0Fu) { return 0; }          /* LFN entry     */
  if (attr & 0x06u) { return 0; }                     /* hidden/system */
  return 1;
}

/* Format an 8.3 entry into "NAME.EXT" (trailing spaces trimmed). */
static void entry_to_name(const uint8_t *e, char *out)
{
  uint8_t i, pos = 0, namelen = 8u;
  while (namelen > 0u && e[namelen - 1u] == ' ') { namelen--; }
  for (i = 0; i < namelen; i++) { out[pos++] = (char)e[i]; }
  uint8_t extlen = 3u;
  int has_ext = 0;
  while (extlen > 0u && e[8u + extlen - 1u] == ' ') { extlen--; }
  if (extlen > 0u) {
    has_ext = 1;
    out[pos++] = '.';
    for (i = 0; i < extlen; i++) { out[pos++] = (char)e[8u + i]; }
  }
  (void)has_ext;
  out[pos] = '\0';
}

typedef struct {
  int (*cb)(const char *name, uint32_t size, void *user);
  void *user;
  int   stop;
} list_ctx_t;

static int list_visit(const uint8_t *e, void *user)
{
  list_ctx_t *c = (list_ctx_t *)user;
  if (!entry_is_file(e)) { return 0; }
  char name[13];
  entry_to_name(e, name);
  uint32_t size = rd_u32(e + 28);
  if (c->cb(name, size, c->user)) { c->stop = 1; return 1; }
  return 0;
}

int sdfat_list_root(const sdfat_t *fs,
                    int (*cb)(const char *name, uint32_t size, void *user),
                    void *user)
{
  if (!fs->mounted) { return -1; }
  list_ctx_t ctx = { cb, user, 0 };
  int rc = sdfat_walk_root(fs, list_visit, &ctx);
  return (rc == 0) ? 0 : rc;
}

/* --- find by 8.3 name --- */

typedef struct {
  uint8_t target[11];
  sdfat_file_t *fh;
  int   found;
} find_ctx_t;

static int find_visit(const uint8_t *e, void *user)
{
  find_ctx_t *c = (find_ctx_t *)user;
  if (memcmp(e, c->target, 11u) == 0) {
    c->fh->cluster     = (uint32_t)e[20] | ((uint32_t)e[21] << 16);
    c->fh->size        = rd_u32(e + 28);
    c->fh->pos         = 0u;
    c->fh->cur_cluster = 0u;
    c->fh->cur_ordinal = 0u;
    c->found = 1;
    return 1;                              /* stop the walk */
  }
  return 0;
}

/* Build the 11-byte space-padded 8.3 from a user name (upper-cased). */
static void make_83(const char *name, uint8_t out[11])
{
  for (int i = 0; i < 11; i++) { out[i] = (uint8_t)' '; }
  int i = 0, j = 0;
  while (name[i] && name[i] != '.' && j < 8) {
    char c = name[i];
    if (c >= 'a' && c <= 'z') { c = (char)(c - 32); }
    out[j++] = (uint8_t)c;
    i++;
  }
  if (name[i] == '.') {
    i++;
    int k = 0;
    while (name[i] && name[i] != '.' && k < 3) {
      char c = name[i];
      if (c >= 'a' && c <= 'z') { c = (char)(c - 32); }
      out[8 + k] = (uint8_t)c;
      i++;
      k++;
    }
  }
}

int sdfat_open(const sdfat_t *fs, const char *name, sdfat_file_t *fh)
{
  if (!fs->mounted) { return -1; }
  uint8_t target[11];
  make_83(name, target);
  find_ctx_t ctx = { { 0 }, fh, 0 };
  memcpy(ctx.target, target, 11u);
  int rc = sdfat_walk_root(fs, find_visit, &ctx);
  if (rc != 0) { return rc; }
  return ctx.found ? 0 : -1;
}

int sdfat_read(const sdfat_t *fs, sdfat_file_t *fh, uint8_t *buf, uint32_t len)
{
  if (!fs->mounted || !fh) { return -1; }
  if (fh->pos >= fh->size) { return 0; }                 /* EOF */
  if (fh->pos + len > fh->size) { len = fh->size - fh->pos; }

  uint32_t bpc = (uint32_t)fs->sectors_per_cluster * fs->sector_size;
  uint8_t sec[SDFAT_SEC_BUF];
  uint32_t done = 0;

  if (fh->cur_cluster == 0u) {          /* first read: seed chain state */
    fh->cur_cluster = fh->cluster;
    fh->cur_ordinal = 0u;
  }

  while (done < len) {
    /* Sequential read: walk the FAT chain forward until cur_cluster is the one
       holding fh->pos (monotonic — no seeking backwards). */
    uint32_t want_ordinal = fh->pos / bpc;
    while (fh->cur_ordinal < want_ordinal) {
      fh->cur_cluster = fat_get(fs, fh->cur_cluster);
      if (fat_is_end(fs, fh->cur_cluster)) { return (int)done; } /* truncated */
      fh->cur_ordinal++;
    }
    uint32_t off_in_cluster = fh->pos % bpc;
    uint32_t want_sec  = off_in_cluster / fs->sector_size;
    uint32_t want_byte = off_in_cluster % fs->sector_size;

    uint32_t disk_sector = cluster_sector(fs, fh->cur_cluster) + want_sec;
    if (fs->read(disk_sector, sec, 1)) { return (int)(done ? done : -1); }

    uint32_t can = fs->sector_size - want_byte;
    if (can > len - done) { can = len - done; }
    memcpy(buf + done, sec + want_byte, can);
    done += can;
    fh->pos += can;
  }
  return (int)done;
}