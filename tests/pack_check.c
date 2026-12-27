/* Builds revision-30 packs in memory, checks the reader on them and on
   broken copies, then fuzzes it. Run under the sanitizers:
   cc -std=c99 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all \
     -I.. -I../../../ziran/ziran/src ../pack.c pack_check.c -o pack_check && ./pack_check 200000
 */

#include "../pack.h"
#include "zx/sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  unsigned char *bytes;
  size_t length;
} Bytes;

static void put(Bytes *out, const void *data, size_t length) {
  out->bytes = realloc(out->bytes, out->length + length + 1);
  memcpy(out->bytes + out->length, data, length);
  out->length += length;
}

static void put_u32(Bytes *out, uint32_t value) {
  unsigned char bytes[4] = {(unsigned char)value, (unsigned char)(value >> 8),
                            (unsigned char)(value >> 16), (unsigned char)(value >> 24)};
  put(out, bytes, 4);
}

static void put_u64(Bytes *out, uint64_t value) {
  put_u32(out, (uint32_t)value);
  put_u32(out, (uint32_t)(value >> 32));
}

static void digest(const Bytes *data, unsigned char out[32]) {
  char hex[65];
  zx_sha256_hex((const char *)data->bytes, data->length, hex);
  for (int at = 0; at < 32; at++) {
    unsigned value;
    sscanf(hex + at * 2, "%2x", &value);
    out[at] = (unsigned char)value;
  }
}

typedef struct {
  uint32_t kind;
  Bytes data;
} Part;

/* A pack with these files (sorted), optionally with module linkage, a host
   interface and a debug attachment. */
static Bytes build(const char *const *names, const char *const *datas, int count,
                   int linkage) {
  Bytes program = {0}, files = {0}, link = {0}, interface = {0}, debug = {0};
  put(&program, "LIR program bytes", 17);
  put_u32(&files, (uint32_t)count);
  for (int index = 0; index < count; index++) {
    put_u32(&files, (uint32_t)strlen(names[index]));
    put(&files, names[index], strlen(names[index]));
    put_u32(&files, (uint32_t)strlen(datas[index]));
    put(&files, datas[index], strlen(datas[index]));
  }
  uint64_t mask = linkage ? 3 : 1;
  uint32_t entry = 7;
  Bytes hashed = {0};
  unsigned char program_id[32], asset_id[32], content_id[32];
  put(&hashed, "ZX30-PROGRAM", 13);
  put(&hashed, program.bytes, program.length);
  digest(&hashed, program_id);
  hashed.length = 0;
  put(&hashed, "ZX30-ASSETS", 12);
  put(&hashed, files.bytes, files.length);
  digest(&hashed, asset_id);
  hashed.length = 0;
  if (linkage) {
    put(&link, "linkage", 7);
    put(&interface, "interface", 9);
    put(&hashed, "ZX30-MODULE-CONTENT", 20);
  } else {
    put(&hashed, "ZX30-CONTENT", 13);
  }
  put_u32(&hashed, entry);
  put_u64(&hashed, mask);
  put(&hashed, program_id, 32);
  put(&hashed, asset_id, 32);
  if (linkage) {
    put_u64(&hashed, link.length);
    put(&hashed, link.bytes, link.length);
    put_u64(&hashed, interface.length);
    put(&hashed, interface.bytes, interface.length);
  }
  digest(&hashed, content_id);
  free(hashed.bytes);
  put(&debug, "debug", 5);

  Bytes manifest = {0};
  put_u32(&manifest, 1);
  put_u32(&manifest, 7);
  put_u32(&manifest, entry);
  put_u32(&manifest, 0);
  put_u32(&manifest, 0);
  put_u32(&manifest, (uint32_t)count);
  put_u32(&manifest, 0);
  put_u32(&manifest, 0);
  put(&manifest, program_id, 32);
  put(&manifest, asset_id, 32);
  put(&manifest, content_id, 32);

  Part parts[6];
  int part_count = 0;
  parts[part_count++] = (Part){1, manifest};
  parts[part_count++] = (Part){2, program};
  parts[part_count++] = (Part){3, files};
  if (linkage) {
    parts[part_count++] = (Part){5, link};
  }
  parts[part_count++] = (Part){0x80000001u, debug};
  if (linkage) {
    parts[part_count++] = (Part){0x80000003u, interface};
  }
  uint64_t offsets[6];
  uint64_t at = 64 + 32 * (uint64_t)part_count;
  for (int index = 0; index < part_count; index++) {
    at = (at + 7) / 8 * 8;
    offsets[index] = at;
    at += parts[index].data.length;
  }
  Bytes out = {0};
  put(&out, "ZX\0\0", 4);
  put_u32(&out, 30);
  put_u32(&out, 64);
  put_u32(&out, 32);
  put_u64(&out, mask);
  put_u64(&out, 0);
  put_u32(&out, (uint32_t)part_count);
  put_u32(&out, 0);
  put_u64(&out, at);
  put_u64(&out, 64);
  put_u32(&out, 1);
  put_u32(&out, 0);
  for (int index = 0; index < part_count; index++) {
    put_u32(&out, parts[index].kind);
    put_u32(&out, parts[index].kind < 0x80000000u ? 1 : 0);
    put_u64(&out, offsets[index]);
    put_u64(&out, parts[index].data.length);
    put_u32(&out, 8);
    put_u32(&out, 0);
  }
  for (int index = 0; index < part_count; index++) {
    while (out.length < offsets[index]) {
      put(&out, "", 1);
    }
    put(&out, parts[index].data.bytes, parts[index].data.length);
    free(parts[index].data.bytes);
  }
  return out;
}

static int failures;

static void expect(int ok, const char *what) {
  if (!ok) {
    printf("FAIL %s\n", what);
    failures++;
  }
}

static int opens(const Bytes *pack) {
  unsigned char *exact = malloc(pack->length ? pack->length : 1);
  memcpy(exact, pack->bytes, pack->length);
  char error[256];
  ZxPack *opened = zx_pack_open(exact, pack->length, error, sizeof error);
  int ok = opened != NULL;
  zx_pack_close(opened);
  free(exact);
  return ok;
}

static unsigned long long state = 0x243f6a8885a308d3ull;

static unsigned random_below(unsigned bound) {
  state ^= state << 13;
  state ^= state >> 7;
  state ^= state << 17;
  return bound ? (unsigned)(state % bound) : 0;
}

int main(int argc, char **argv) {
  static const char *const names[] = {"assets/a/voice/en/one.ogg",
                                      "assets/a/voice/en/two.ogg", "assets/b.zip"};
  static const char *const datas[] = {"OggS one", "OggS two", "PK course"};
  Bytes simple = build(names, datas, 3, 0);
  Bytes module = build(names, datas, 3, 1);
  char error[256];
  ZxPack *pack = zx_pack_open(simple.bytes, simple.length, error, sizeof error);
  expect(pack && pack->file_count == 3, "simple pack opens");
  if (pack) {
    const ZxPackFile *file = zx_pack_find(pack, "assets/a/voice/en/two.ogg");
    expect(file && file->data_length == 8 && memcmp(file->data, "OggS two", 8) == 0,
           "find a file");
    expect(!zx_pack_find(pack, "assets/a/voice/en/three.ogg"), "missing file");
    zx_pack_close(pack);
  }
  expect(opens(&module), "module pack with linkage and interface opens");

  static const char *const unsorted[] = {"b", "a"};
  static const char *const two[] = {"1", "2"};
  Bytes bad_order = build(unsorted, two, 2, 0);
  expect(!opens(&bad_order), "unsorted files refused");
  static const char *const parent[] = {"../escape"};
  Bytes escape = build(parent, two, 1, 0);
  expect(!opens(&escape), "parent path refused");
  static const char *const colon[] = {"c:/x"};
  Bytes drive = build(colon, two, 1, 0);
  expect(!opens(&drive), "colon name refused");

  /* Any single changed byte in the identified parts breaks the pack. */
  /* Fields the released resource-only reader leaves to the executable
     reader may change: the optional feature hints, the manifest's payload
     schema, capability and target-only counts, and the optional debug
     attachment (its kind and bytes), which no identity covers. */
  size_t manifest = (size_t)(simple.bytes[72] | simple.bytes[73] << 8);
  size_t debug_record = 64 + 3 * 32;
  size_t debug_at =
      (size_t)(simple.bytes[debug_record + 8] | simple.bytes[debug_record + 9] << 8);
  int refused = 0, tried = 0;
  for (size_t at = 0; at < simple.length; at++) {
    int ignored = (at >= 24 && at < 32) || (at >= manifest + 4 && at < manifest + 8) ||
                  (at >= manifest + 12 && at < manifest + 20) ||
                  (at >= debug_record && at < debug_record + 4) ||
                  (at >= debug_at && at < debug_at + 5);
    if (ignored) {
      continue;
    }
    Bytes copy = {malloc(simple.length), simple.length};
    memcpy(copy.bytes, simple.bytes, simple.length);
    copy.bytes[at] ^= 0x01;
    tried++;
    refused += !opens(&copy);
    free(copy.bytes);
  }
  expect(refused == tried, "every flipped bit refused");
  for (size_t cut = 0; cut < simple.length; cut++) {
    Bytes copy = {simple.bytes, cut};
    expect(!opens(&copy), "truncation refused");
  }

  long iterations = argc > 1 ? atol(argv[1]) : 20000;
  long loaded = 0;
  for (long iteration = 0; iteration < iterations; iteration++) {
    const Bytes *source = random_below(2) ? &simple : &module;
    Bytes copy = {malloc(source->length + 64), source->length};
    memcpy(copy.bytes, source->bytes, source->length);
    int edits = 1 + (int)random_below(4);
    for (int edit = 0; edit < edits && copy.length; edit++) {
      size_t at = random_below((unsigned)copy.length);
      switch (random_below(4)) {
      case 0:
        copy.bytes[at] ^= (unsigned char)(1u << random_below(8));
        break;
      case 1:
        copy.bytes[at] = (unsigned char)random_below(256);
        break;
      case 2:
        copy.length = at;
        break;
      default:
        copy.bytes[at] = 0xff;
        break;
      }
    }
    unsigned char *exact = malloc(copy.length ? copy.length : 1);
    memcpy(exact, copy.bytes, copy.length);
    ZxPack *opened = zx_pack_open(exact, copy.length, error, sizeof error);
    if (opened) {
      loaded++;
      volatile unsigned sink = 0;
      for (size_t index = 0; index < opened->file_count; index++) {
        if (opened->files[index].data_length) {
          sink += opened->files[index].data[opened->files[index].data_length - 1];
        }
      }
      zx_pack_close(opened);
    }
    free(exact);
    free(copy.bytes);
  }
  free(simple.bytes);
  free(module.bytes);
  free(bad_order.bytes);
  free(escape.bytes);
  free(drive.bytes);
  printf("%ld mutants, %ld opened\n%s\n", iterations, loaded,
         failures ? "pack checks failed" : "pack checks passed");
  return failures != 0;
}
