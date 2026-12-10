/* Waozi app packs: the files a downloaded pack carries. A pack is a
   revision-30 container as the released apps published them; only its
   files are read, never its program. The header, directory, manifest and
   files are checked as the released resource-only reader checked them,
   including the program, file and content SHA-256 identities, before any
   file is exposed. */

#ifndef ZIRAN_GRANTS_PACK_H
#define ZIRAN_GRANTS_PACK_H

#include <stddef.h>
#include <stdint.h>

enum {
  ZX_PACK_BYTES_MAX = 268435456,
  ZX_PACK_FILES_MAX = 65536,
  ZX_PACK_NAME_MAX = 4096
};

typedef struct {
  /* Borrowed from the pack's bytes. */
  const unsigned char *name;
  size_t name_length;
  const unsigned char *data;
  size_t data_length;
} ZxPackFile;

typedef struct {
  ZxPackFile *files;
  size_t file_count;
  unsigned char program_identity[32];
  unsigned char asset_identity[32];
  unsigned char content_identity[32];
} ZxPack;

/* Reads a pack; NULL with a message for anything malformed, unsupported
   or not matching its identities. The pack borrows `bytes`. */
ZxPack *zx_pack_open(const unsigned char *bytes, size_t length, char *error,
                     size_t error_size);
void zx_pack_close(ZxPack *pack);

/* The file with this name, or NULL. */
const ZxPackFile *zx_pack_find(const ZxPack *pack, const char *name);

#endif
