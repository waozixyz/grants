/* Reads the files of a revision-30 pack container, following the released
   container format: a 64-byte header, a strictly ordered directory of
   32-byte records, a 128-byte manifest, the program payload (never read,
   only hashed), the sorted file table and optional attachments. */

#include "pack.h"
#include "zx/sha256.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
  HEADER_SIZE = 64,
  RECORD_SIZE = 32,
  MANIFEST_SIZE = 128,
  KIND_MANIFEST = 1,
  KIND_PROGRAM = 2,
  KIND_FILES = 3,
  KIND_RESERVED = 4,
  KIND_LINKAGE = 5
};

static const uint32_t KIND_HOST_INTERFACE = 0x80000003u;

/* --- Hashing ----------------------------------------------------------------- */

typedef struct {
  uint32_t state[8];
  unsigned char block[64];
  size_t used;
  unsigned long long length;
} Hash;

static void hash_start(Hash *hash) {
  static const uint32_t initial[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                      0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  memcpy(hash->state, initial, sizeof initial);
  hash->used = 0;
  hash->length = 0;
}

static void hash_add(Hash *hash, const void *data, size_t length) {
  const unsigned char *bytes = data;
  hash->length += length;
  while (length > 0) {
    size_t take = 64 - hash->used;
    if (take > length) {
      take = length;
    }
    memcpy(hash->block + hash->used, bytes, take);
    hash->used += take;
    bytes += take;
    length -= take;
    if (hash->used == 64) {
      zx_sha256_compress(hash->state, hash->block);
      hash->used = 0;
    }
  }
}

static void hash_u32(Hash *hash, uint32_t value) {
  unsigned char bytes[4] = {(unsigned char)value, (unsigned char)(value >> 8),
                            (unsigned char)(value >> 16), (unsigned char)(value >> 24)};
  hash_add(hash, bytes, 4);
}

static void hash_u64(Hash *hash, uint64_t value) {
  unsigned char bytes[8];
  for (int at = 0; at < 8; at++) {
    bytes[at] = (unsigned char)(value >> (8 * at));
  }
  hash_add(hash, bytes, 8);
}

static void hash_end(Hash *hash, unsigned char out[32]) {
  unsigned long long bits = hash->length * 8;
  unsigned char pad = 0x80;
  hash_add(hash, &pad, 1);
  unsigned char zero = 0;
  while (hash->used != 56) {
    hash_add(hash, &zero, 1);
  }
  unsigned char tail[8];
  for (int at = 0; at < 8; at++) {
    tail[at] = (unsigned char)(bits >> (56 - 8 * at));
  }
  hash_add(hash, tail, 8);
  for (int word = 0; word < 8; word++) {
    for (int part = 0; part < 4; part++) {
      out[word * 4 + part] = (unsigned char)(hash->state[word] >> (24 - 8 * part));
    }
  }
}

/* --- Reading ------------------------------------------------------------------ */

static int fail(char *error, size_t size, const char *format, ...) {
  if (error && size) {
    va_list args;
    va_start(args, format);
    vsnprintf(error, size, format, args);
    va_end(args);
  }
  return 0;
}

static uint32_t u32(const unsigned char *bytes) {
  return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 |
         (uint32_t)bytes[3] << 24;
}

static uint64_t u64(const unsigned char *bytes) {
  return (uint64_t)u32(bytes) | (uint64_t)u32(bytes + 4) << 32;
}

typedef struct {
  uint32_t kind;
  uint32_t flags;
  uint64_t offset;
  uint64_t length;
} Section;

/* A relative file name: no empty, "." or ".." part, no leading or trailing
   '/', backslash, colon or NUL. */
static int name_valid(const unsigned char *name, size_t length) {
  if (length == 0 || length > ZX_PACK_NAME_MAX || name[0] == '/' ||
      name[length - 1] == '/') {
    return 0;
  }
  size_t part = 0;
  for (size_t at = 0; at <= length; at++) {
    unsigned char c = at < length ? name[at] : '/';
    if (c == '\\' || c == ':' || c == '\0') {
      return 0;
    }
    if (c == '/') {
      if (part == 0 || (part == 1 && name[at - 1] == '.') ||
          (part == 2 && name[at - 1] == '.' && name[at - 2] == '.')) {
        return 0;
      }
      part = 0;
    } else {
      part++;
    }
  }
  return 1;
}

static int before(const ZxPackFile *a, const ZxPackFile *b) {
  size_t common = a->name_length < b->name_length ? a->name_length : b->name_length;
  int order = memcmp(a->name, b->name, common);
  return order < 0 || (order == 0 && a->name_length < b->name_length);
}

static int read_files(ZxPack *pack, const unsigned char *bytes, uint64_t length,
                      char *error, size_t size) {
  if (length < 4) {
    return fail(error, size, "pack file table is cut short");
  }
  uint32_t count = u32(bytes);
  if (count > ZX_PACK_FILES_MAX) {
    return fail(error, size, "pack has too many files");
  }
  pack->files = calloc(count ? count : 1, sizeof *pack->files);
  if (!pack->files) {
    return fail(error, size, "out of memory");
  }
  uint64_t at = 4;
  for (uint32_t index = 0; index < count; index++) {
    if (length - at < 4) {
      return fail(error, size, "pack file %u is cut short", index);
    }
    uint32_t name_length = u32(bytes + at);
    at += 4;
    if (name_length > length - at) {
      return fail(error, size, "pack file %u name runs past its table", index);
    }
    ZxPackFile *file = &pack->files[index];
    file->name = bytes + at;
    file->name_length = name_length;
    at += name_length;
    if (length - at < 4) {
      return fail(error, size, "pack file %u is cut short", index);
    }
    uint32_t data_length = u32(bytes + at);
    at += 4;
    if (data_length > length - at) {
      return fail(error, size, "pack file %u data runs past its table", index);
    }
    file->data = bytes + at;
    file->data_length = data_length;
    at += data_length;
    if (!name_valid(file->name, file->name_length)) {
      return fail(error, size, "pack file %u has an invalid name", index);
    }
    if (index > 0 && !before(&pack->files[index - 1], file)) {
      return fail(error, size, "pack files are not sorted or repeat a name");
    }
    pack->file_count++;
  }
  if (at != length) {
    return fail(error, size, "pack file table has trailing bytes");
  }
  return 1;
}

static int open_pack(ZxPack *pack, const unsigned char *bytes, size_t length,
                     char *error, size_t size) {
  if (length < HEADER_SIZE || length > ZX_PACK_BYTES_MAX) {
    return fail(error, size, "pack is empty or too large");
  }
  if (memcmp(bytes, "ZX\0\0", 4) != 0 || u32(bytes + 4) != 30 ||
      u32(bytes + 8) != HEADER_SIZE || u32(bytes + 12) != RECORD_SIZE) {
    return fail(error, size, "pack is not a revision-30 container");
  }
  uint64_t required = u64(bytes + 16);
  uint32_t count = u32(bytes + 32);
  if (!(required & 1) || (required & ~(uint64_t)3)) {
    return fail(error, size, "pack has unknown required features");
  }
  if (count < 3 || count > 1024 || u32(bytes + 36) != 0 || u64(bytes + 40) != length ||
      u64(bytes + 48) != HEADER_SIZE || u32(bytes + 56) != 1 || u32(bytes + 60) != 0) {
    return fail(error, size, "pack header is invalid");
  }
  uint64_t directory_end = HEADER_SIZE + (uint64_t)count * RECORD_SIZE;
  if (directory_end > length) {
    return fail(error, size, "pack directory runs past the file");
  }
  const Section *found[6] = {NULL, NULL, NULL, NULL, NULL, NULL};
  const Section *host_interface = NULL;
  Section *sections = calloc(count, sizeof *sections);
  if (!sections) {
    return fail(error, size, "out of memory");
  }
  uint64_t previous_end = directory_end;
  uint32_t previous_kind = 0;
  int ok = 1;
  for (uint32_t index = 0; index < count && ok; index++) {
    const unsigned char *record = bytes + HEADER_SIZE + (uint64_t)index * RECORD_SIZE;
    Section *section = &sections[index];
    section->kind = u32(record);
    section->flags = u32(record + 4);
    section->offset = u64(record + 8);
    section->length = u64(record + 16);
    uint32_t alignment = u32(record + 24);
    int required_section = section->flags & 1;
    if ((index > 0 && section->kind <= previous_kind) || (section->flags & ~1u) ||
        u32(record + 28) != 0 || alignment == 0 || alignment > 4096 ||
        (alignment & (alignment - 1))) {
      ok = fail(error, size, "pack directory record %u is invalid", index);
      break;
    }
    uint64_t aligned = (previous_end + alignment - 1) / alignment * alignment;
    if (section->offset != aligned || section->offset > length ||
        section->length > length - section->offset) {
      ok = fail(error, size, "pack section %u is misplaced", index);
      break;
    }
    for (uint64_t at = previous_end; at < aligned; at++) {
      if (bytes[at] != 0) {
        ok = fail(error, size, "pack has non-zero padding");
        break;
      }
    }
    previous_end = section->offset + section->length;
    previous_kind = section->kind;
    if (section->kind >= KIND_MANIFEST && section->kind <= KIND_LINKAGE) {
      if (section->kind == KIND_RESERVED || !required_section) {
        ok = fail(error, size, "pack section kind %u is unsupported", section->kind);
        break;
      }
      found[section->kind] = section;
    } else if (section->kind == KIND_HOST_INTERFACE) {
      host_interface = section;
    } else if (required_section) {
      ok = fail(error, size, "pack requires an unknown section %u", section->kind);
      break;
    }
  }
  if (ok && previous_end != length) {
    ok = fail(error, size, "pack has trailing bytes");
  }
  if (ok && (!found[KIND_MANIFEST] || !found[KIND_PROGRAM] || !found[KIND_FILES] ||
             found[KIND_MANIFEST]->length != MANIFEST_SIZE ||
             found[KIND_PROGRAM]->length == 0 ||
             (found[KIND_LINKAGE] != NULL) != ((required & 2) != 0) ||
             (found[KIND_LINKAGE] && found[KIND_LINKAGE]->length == 0))) {
    ok = fail(error, size, "pack sections are incomplete");
  }
  if (ok) {
    const unsigned char *manifest = bytes + found[KIND_MANIFEST]->offset;
    uint32_t entry = u32(manifest + 8);
    if (u32(manifest) != 1 || (entry & 0x80000000u) || u32(manifest + 12) > 4096 ||
        u32(manifest + 24) != 0 || u32(manifest + 28) != 0) {
      ok = fail(error, size, "pack manifest is invalid");
    }
    if (ok) {
      ok = read_files(pack, bytes + found[KIND_FILES]->offset,
                      found[KIND_FILES]->length, error, size);
    }
    if (ok && u32(manifest + 20) != pack->file_count) {
      ok = fail(error, size, "pack manifest counts another number of files");
    }
    if (ok) {
      Hash hash;
      hash_start(&hash);
      hash_add(&hash, "ZX30-PROGRAM", 13);
      hash_add(&hash, bytes + found[KIND_PROGRAM]->offset, found[KIND_PROGRAM]->length);
      hash_end(&hash, pack->program_identity);
      hash_start(&hash);
      hash_add(&hash, "ZX30-ASSETS", 12);
      hash_add(&hash, bytes + found[KIND_FILES]->offset, found[KIND_FILES]->length);
      hash_end(&hash, pack->asset_identity);
      hash_start(&hash);
      if (required & 2) {
        hash_add(&hash, "ZX30-MODULE-CONTENT", 20);
      } else {
        hash_add(&hash, "ZX30-CONTENT", 13);
      }
      hash_u32(&hash, entry);
      hash_u64(&hash, required);
      hash_add(&hash, pack->program_identity, 32);
      hash_add(&hash, pack->asset_identity, 32);
      if (required & 2) {
        hash_u64(&hash, found[KIND_LINKAGE]->length);
        hash_add(&hash, bytes + found[KIND_LINKAGE]->offset,
                 found[KIND_LINKAGE]->length);
        uint64_t interface_length = host_interface ? host_interface->length : 0;
        hash_u64(&hash, interface_length);
        if (host_interface) {
          hash_add(&hash, bytes + host_interface->offset, host_interface->length);
        }
      }
      hash_end(&hash, pack->content_identity);
      if (memcmp(manifest + 32, pack->program_identity, 32) != 0 ||
          memcmp(manifest + 64, pack->asset_identity, 32) != 0 ||
          memcmp(manifest + 96, pack->content_identity, 32) != 0) {
        ok = fail(error, size, "pack identities do not match its contents");
      }
    }
  }
  free(sections);
  return ok;
}

ZxPack *zx_pack_open(const unsigned char *bytes, size_t length, char *error,
                     size_t error_size) {
  if (error && error_size) {
    error[0] = '\0';
  }
  if (!bytes) {
    fail(error, error_size, "pack has no bytes");
    return NULL;
  }
  ZxPack *pack = calloc(1, sizeof *pack);
  if (!pack) {
    fail(error, error_size, "out of memory");
    return NULL;
  }
  if (!open_pack(pack, bytes, length, error, error_size)) {
    zx_pack_close(pack);
    return NULL;
  }
  return pack;
}

void zx_pack_close(ZxPack *pack) {
  if (pack) {
    free(pack->files);
    free(pack);
  }
}

const ZxPackFile *zx_pack_find(const ZxPack *pack, const char *name) {
  if (!pack || !name) {
    return NULL;
  }
  size_t length = strlen(name);
  size_t low = 0, high = pack->file_count;
  while (low < high) {
    size_t middle = (low + high) / 2;
    const ZxPackFile *file = &pack->files[middle];
    size_t common = file->name_length < length ? file->name_length : length;
    int order = memcmp(file->name, name, common);
    if (order == 0) {
      order = file->name_length < length ? -1 : file->name_length > length ? 1 : 0;
    }
    if (order == 0) {
      return file;
    }
    if (order < 0) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return NULL;
}
