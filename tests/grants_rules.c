/* The shared C rules of grants.h, as C callers use them. Run under the
   sanitizers against the Ziran runtime library:
   cc -std=c99 -g -O1 -ffunction-sections -fdata-sections \
     -fsanitize=address,undefined -fno-sanitize-recover=all \
     -I.. -I../../../ziran/ziran/src -iquote ../../../ziran/ziran/modules/json \
     ../grants.c ../pack.c ../../../ziran/ziran/modules/json/host.c grants_rules.c \
     -Wl,--gc-sections ../../../ziran/ziran/build/libzx.a -lm -o grants_rules && ./grants_rules
 */

#include "../grants.h"
#include "zx/sha256.h"

#include <stdio.h>
#include <string.h>

static int failures, checks;

static void check(int ok, const char *name) {
  checks++;
  if (!ok) {
    failures++;
    printf("FAIL %s\n", name);
  }
}

static int token(ZxGrantsFamily family, const char *text, double expires, double now) {
  return zx_grants_token_valid(family, text, strlen(text), expires, now);
}

static void repeat(char *out, char c, size_t count) {
  memset(out, c, count);
  out[count] = '\0';
}

int main(void) {
  const double now = 2000000000;
  char text[600];

  check(zx_grants_product_valid("inbe.practice.taichi", 20), "product");
  check(!zx_grants_product_valid("Inbe", 4), "upper-case product");
  check(!zx_grants_product_valid("", 0), "empty product");
  repeat(text, 'a', 48);
  check(!zx_grants_product_valid(text, 48), "product of 48");

  repeat(text, 'a', 64);
  check(zx_grants_owner_valid(text, 64), "owner");
  check(!zx_grants_owner_valid(text, 63), "short owner");
  text[3] = 'A';
  check(!zx_grants_owner_valid(text, 64), "upper-case owner");
  text[3] = 'g';
  check(!zx_grants_owner_valid(text, 64), "non-hex owner");

  check(zx_grants_price_valid(1, 1, 0), "price equal to regular");
  check(zx_grants_price_valid(50000000, 100000000, now), "offer price");
  check(!zx_grants_price_valid(0, 1, 0), "price above zero");
  check(!zx_grants_price_valid(2, 1, 0), "regular at least the price");
  check(!zx_grants_price_valid(1.5, 2, 0), "whole price");
  check(!zx_grants_price_valid(1, 1, 0.5), "whole trial end");

  /* Practice: 16 to 510 of [0-9A-Za-z_.-], still valid at now. */
  check(token(ZX_GRANTS_PRACTICE, "abc_DEF-012.xyz9", now + 1, now), "practice token of 16");
  check(!token(ZX_GRANTS_PRACTICE, "abc_DEF-012.xyz", now + 1, now), "practice token of 15");
  repeat(text, 'a', 510);
  check(token(ZX_GRANTS_PRACTICE, text, now + 1, now), "practice token of 510");
  repeat(text, 'a', 511);
  check(!token(ZX_GRANTS_PRACTICE, text, now + 1, now), "practice token of 511");
  check(!token(ZX_GRANTS_PRACTICE, "abcdefghijklmno/", now + 1, now), "practice token with /");
  check(!token(ZX_GRANTS_PRACTICE, "abc_DEF-012.xyz9", now, now), "expired practice token");
  check(!token(ZX_GRANTS_PRACTICE, "abc_DEF-012.xyz9", now + 0.5, now), "fractional expiry");

  /* Island: base64url of at least 88 with exactly one '.', at most an hour. */
  repeat(text, 'A', 88);
  text[57] = '.';
  check(token(ZX_GRANTS_ISLAND, text, now + 3600, now), "island token of 88");
  check(!token(ZX_GRANTS_ISLAND, text, now + 3601, now), "island token beyond an hour");
  check(!token(ZX_GRANTS_ISLAND, text, now, now), "expired island token");
  check(!token(ZX_GRANTS_ISLAND, text + 1, now + 60, now), "island token of 87");
  text[20] = '.';
  check(!token(ZX_GRANTS_ISLAND, text, now + 60, now), "island token with two dots");
  repeat(text, 'A', 88);
  check(!token(ZX_GRANTS_ISLAND, text, now + 60, now), "island token without a dot");
  text[0] = '.';
  check(!token(ZX_GRANTS_ISLAND, text, now + 60, now), "island token starting with a dot");
  repeat(text, 'A', 88);
  text[87] = '.';
  check(!token(ZX_GRANTS_ISLAND, text, now + 60, now), "island token ending with a dot");
  repeat(text, 'A', 88);
  text[57] = '.';
  text[10] = '+';
  check(!token(ZX_GRANTS_ISLAND, text, now + 60, now), "island token with +");

  check(zx_grants_grant_reusable(now + 61, now), "grant with 61 s left");
  check(!zx_grants_grant_reusable(now + 60, now), "grant with 60 s left");

  /* Pack addresses. */
  char hash[65], url[ZX_GRANTS_URL_MAX + 1];
  zx_sha256_hex("pack", 4, hash);
  check(zx_grants_pack_url(url, sizeof url, "https://api.waozi.xyz", "api/v2/packages/inbe.practices",
                           hash, NULL) &&
            strcmp(url + strlen(url) - 3, ".zx") == 0,
        "free pack address");
  check(zx_grants_pack_url(url, sizeof url, "http://127.0.0.1:18080", "api/v2/packages/x", hash,
                           "abc_DEF-012.xyz9"),
        "paid pack address on a loopback node");
  check(!zx_grants_pack_url(url, sizeof url, "http://node.example", "api", hash, NULL),
        "plain-http node");
  check(!zx_grants_pack_url(url, sizeof url, "https://api.waozi.xyz", "api/../x", hash, NULL),
        "dot segment");
  check(!zx_grants_pack_url(url, 10, "https://api.waozi.xyz", "api", hash, NULL),
        "address that does not fit");

  /* Size cap and SHA-256. */
  check(zx_grants_pack_matches((const unsigned char *)"pack", 4, 4, hash), "pack matches");
  check(!zx_grants_pack_matches((const unsigned char *)"pack", 4, 3, hash), "pack size");
  check(!zx_grants_pack_matches((const unsigned char *)"pacK", 4, 4, hash), "pack hash");

  /* ZX01 images: revisions 1 and 2, own size, legacy or compact features. */
  unsigned char image[20] = {'Z', 'X', '0', '1', 1, 0, 0, 0, 20, 0, 0, 0, 0, 0, 0, 0, 'b', 'o', 'd', 'y'};
  for (unsigned revision = 0; revision < 5; revision++) {
    image[4] = (unsigned char)revision;
    zx_sha256_hex((const char *)image, sizeof image, hash);
    int ok = zx_grants_image_matches(image, sizeof image, sizeof image, hash);
    check(ok == (revision == 1 || revision == 2), "ZX01 revision");
  }
  image[4] = 2;
  for (unsigned features = 0; features < 256; features++) {
    image[12] = (unsigned char)features;
    zx_sha256_hex((const char *)image, sizeof image, hash);
    int ok = zx_grants_image_matches(image, sizeof image, sizeof image, hash);
    check(ok == (features == 0 || features == 7 || features == 23 || features == 39 || features == 55),
          "ZX01 features");
  }
  image[12] = 55;
  image[15] = 1;
  zx_sha256_hex((const char *)image, sizeof image, hash);
  check(!zx_grants_image_matches(image, sizeof image, sizeof image, hash), "unknown high feature");
  image[15] = 0;
  image[8] = 19;
  zx_sha256_hex((const char *)image, sizeof image, hash);
  check(!zx_grants_image_matches(image, sizeof image, sizeof image, hash), "header size");
  image[8] = 20;
  image[3] = '2';
  zx_sha256_hex((const char *)image, sizeof image, hash);
  check(!zx_grants_image_matches(image, sizeof image, sizeof image, hash), "magic");

  printf("%d checks, %d failed\n", checks, failures);
  return failures != 0;
}
