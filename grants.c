/* Paid content checks and the node's answers, as the released Breeze and
   Shovey clients read them (legacy apps/breeze src/storage/practice_unlocks.zi,
   src/practices/practice_downloads.zi and games/shovey src/island_*.zi). */

#include "grants.h"
#include "zx/json.h"
#include "zx/runtime.h"
#include "zx/sha256.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Island grants last at most an hour. */
enum { ISLAND_TOKEN_MIN = 88, ISLAND_LIFETIME = 3600, PRACTICE_TOKEN_MIN = 16 };

/* The largest Dew amount in integer millionths an answer may carry. */
static const double units_max = 1e15;

static int lower_alnum(char c) {
  return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

static int base64url(char c) {
  return lower_alnum(c) || (c >= 'A' && c <= 'Z') || c == '-' || c == '_';
}

int zx_grants_product_valid(const char *product, size_t length) {
  if (!product || length == 0 || length > ZX_GRANTS_PRODUCT_MAX) {
    return 0;
  }
  for (size_t at = 0; at < length; at++) {
    char c = product[at];
    if (!lower_alnum(c) && c != '.' && c != '_' && c != '-') {
      return 0;
    }
  }
  return 1;
}

int zx_grants_token_valid(ZxGrantsFamily family, const char *token, size_t length,
                          double expires_at, double now) {
  if (!token || !(expires_at > now) || expires_at != floor(expires_at)) {
    return 0;
  }
  if (family == ZX_GRANTS_PRACTICE) {
    /* The grant becomes one segment of the download path. */
    if (length < PRACTICE_TOKEN_MIN || length > ZX_GRANTS_TOKEN_MAX) {
      return 0;
    }
    for (size_t at = 0; at < length; at++) {
      if (!base64url(token[at]) && token[at] != '.') {
        return 0;
      }
    }
    return 1;
  }
  if (family != ZX_GRANTS_ISLAND || length < ISLAND_TOKEN_MIN ||
      length > ZX_GRANTS_TOKEN_MAX || expires_at > now + ISLAND_LIFETIME) {
    return 0;
  }
  int dots = 0;
  for (size_t at = 0; at < length; at++) {
    if (token[at] == '.') {
      dots++;
    } else if (!base64url(token[at])) {
      return 0;
    }
  }
  return dots == 1 && token[0] != '.' && token[length - 1] != '.';
}

static int sha256_hex(const char *text) {
  if (!text || strlen(text) != 64) {
    return 0;
  }
  for (size_t at = 0; at < 64; at++) {
    if (!((text[at] >= '0' && text[at] <= '9') ||
          (text[at] >= 'a' && text[at] <= 'f'))) {
      return 0;
    }
  }
  return 1;
}

/* A package route: segments of [a-z0-9._-] separated by single '/', not
   starting or ending with one, no dot segments. */
static int route_valid(const char *route) {
  size_t length = route ? strlen(route) : 0;
  if (length == 0 || length > 256 || route[0] == '/' || route[length - 1] == '/') {
    return 0;
  }
  size_t segment = 0;
  for (size_t at = 0; at <= length; at++) {
    char c = route[at];
    if (c == '/' || c == '\0') {
      if (segment == 0 || (segment == 1 && route[at - 1] == '.') ||
          (segment == 2 && route[at - 1] == '.' && route[at - 2] == '.')) {
        return 0;
      }
      segment = 0;
    } else if (lower_alnum(c) || c == '.' || c == '_' || c == '-') {
      segment++;
    } else {
      return 0;
    }
  }
  return 1;
}

/* An https origin without path, query, credentials or port tricks:
   "https://" then a host of [a-z0-9.-]. */
static int origin_valid(const char *base) {
  if (!base || strncmp(base, "https://", 8) != 0) {
    return 0;
  }
  const char *host = base + 8;
  size_t length = strlen(host);
  if (length == 0 || length > 253 || host[0] == '.' || host[length - 1] == '.') {
    return 0;
  }
  for (size_t at = 0; at < length; at++) {
    if (!lower_alnum(host[at]) && host[at] != '.' && host[at] != '-') {
      return 0;
    }
  }
  return 1;
}

int zx_grants_pack_url(char *out, size_t capacity, const char *base, const char *route,
                       const char *sha256, const char *grant) {
  if (!out || capacity == 0 || !origin_valid(base) || !route_valid(route) ||
      !sha256_hex(sha256)) {
    return 0;
  }
  if (grant) {
    size_t length = strlen(grant);
    if (length < PRACTICE_TOKEN_MIN || length > ZX_GRANTS_TOKEN_MAX) {
      return 0;
    }
    for (size_t at = 0; at < length; at++) {
      if (!base64url(grant[at]) && grant[at] != '.') {
        return 0;
      }
    }
  }
  int written = snprintf(out, capacity, "%s/%s/%s.zx%s%s", base, route, sha256,
                         grant ? "/" : "", grant ? grant : "");
  return written > 0 && (size_t)written < capacity &&
         (size_t)written <= ZX_GRANTS_URL_MAX;
}

int zx_grants_pack_matches(const unsigned char *bytes, size_t length, size_t size,
                           const char *sha256) {
  if (!bytes || length != size || !sha256_hex(sha256)) {
    return 0;
  }
  char digest[65];
  zx_sha256_hex((const char *)bytes, length, digest);
  return memcmp(digest, sha256, 64) == 0;
}

/* --- Answers ---------------------------------------------------------------- */

static ZxValue field(ZxRuntime *r, ZxValue object, const char *name) {
  if (object.type != ZX_OBJECT) {
    return zx_void();
  }
  return zx_get(r, object, zx_utf8(r, name));
}

/* A string field of at most `maximum` UTF-8 bytes, owned by the caller;
   NULL when it is missing or not a string. */
static char *text_field(ZxRuntime *r, ZxValue object, const char *name, size_t maximum,
                        size_t *length) {
  ZxValue value = field(r, object, name);
  if (value.type != ZX_STRING) {
    return NULL;
  }
  char *text = zx_to_utf8_bytes(r, value, length);
  if (!text || *length > maximum || memchr(text, '\0', *length)) {
    free(text);
    return NULL;
  }
  return text;
}

static int integer_field(ZxRuntime *r, ZxValue object, const char *name, double *out) {
  ZxValue value = field(r, object, name);
  if (value.type != ZX_NUMBER || value.number != floor(value.number) ||
      fabs(value.number) > units_max) {
    return 0;
  }
  *out = value.number;
  return 1;
}

static ZxValue parse_whole(ZxRuntime *r, const ZxValue *args, size_t count) {
  if (count < 1 || args[0].type != ZX_STRING || args[0].heap->length > 65536) {
    return zx_void();
  }
  /* The safe parse answers {ok, value, error} instead of raising. */
  ZxValue parsed = zx_json_parse(r, args[0], 1);
  ZxValue ok = field(r, parsed, "ok");
  if (ok.type != ZX_BOOLEAN || ok.number == 0) {
    return zx_void();
  }
  return field(r, parsed, "value");
}

static ZxValue record(ZxRuntime *r, const char *const *names, const ZxValue *values,
                      size_t count) {
  ZxValue keys[8];
  for (size_t index = 0; index < count; index++) {
    keys[index] = zx_utf8(r, names[index]);
  }
  return zx_object(r, keys, values, count);
}

/* {"products":[{"product","price_units","regular_price_units","trial_until"}]}:
   the rows with a usable price; rows that are not are left out, as the
   released client ignored them. */
static ZxValue prices(ZxRuntime *r, ZxValue answer) {
  ZxValue rows = field(r, answer, "products");
  if (rows.type != ZX_ARRAY || rows.heap->length > 256) {
    return zx_void();
  }
  ZxValue *kept = malloc(sizeof *kept * (rows.heap->length ? rows.heap->length : 1));
  if (!kept) {
    zx_error("grants: out of memory");
  }
  size_t count = 0;
  for (size_t index = 0; index < rows.heap->length; index++) {
    ZxValue row = rows.heap->items[index];
    size_t length;
    char *product = text_field(r, row, "product", ZX_GRANTS_PRODUCT_MAX, &length);
    double price, regular, trial;
    if (product && zx_grants_product_valid(product, length) &&
        integer_field(r, row, "price_units", &price) && price > 0 &&
        integer_field(r, row, "regular_price_units", &regular) && regular >= price &&
        integer_field(r, row, "trial_until", &trial)) {
      static const char *const names[] = {"product", "priceUnits", "regularPriceUnits",
                                          "trialUntil"};
      ZxValue values[] = {zx_utf8_bytes(r, product, length), zx_number(price),
                          zx_number(regular), zx_number(trial)};
      kept[count++] = record(r, names, values, 4);
    }
    free(product);
  }
  ZxValue result = zx_array(r, kept, count);
  free(kept);
  return result;
}

static ZxValue native_parse_prices(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                   size_t count) {
  (void)self;
  return prices(r, parse_whole(r, args, count));
}

/* {"unlocks":[{"product"}],"products":[...]}: the owned products and the
   prices; undefined when either list is missing. */
static ZxValue native_parse_unlocks(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                    size_t count) {
  (void)self;
  ZxValue answer = parse_whole(r, args, count);
  ZxValue unlocks = field(r, answer, "unlocks");
  ZxValue rows = prices(r, answer);
  if (unlocks.type != ZX_ARRAY || unlocks.heap->length > 256 || rows.type != ZX_ARRAY) {
    return zx_void();
  }
  ZxValue *owned =
      malloc(sizeof *owned * (unlocks.heap->length ? unlocks.heap->length : 1));
  if (!owned) {
    zx_error("grants: out of memory");
  }
  size_t kept = 0;
  for (size_t index = 0; index < unlocks.heap->length; index++) {
    size_t length;
    char *product = text_field(r, unlocks.heap->items[index], "product",
                               ZX_GRANTS_PRODUCT_MAX, &length);
    if (product && zx_grants_product_valid(product, length)) {
      owned[kept++] = zx_utf8_bytes(r, product, length);
    }
    free(product);
  }
  static const char *const names[] = {"owned", "prices"};
  ZxValue values[] = {zx_array(r, owned, kept), rows};
  free(owned);
  return record(r, names, values, 2);
}

/* Whether a purchase answer unlocked `product`: {"product":..., "unlocked":true}. */
static ZxValue native_parse_purchase(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                     size_t count) {
  (void)self;
  if (count < 2 || args[1].type != ZX_STRING) {
    return zx_boolean(0);
  }
  ZxValue answer = parse_whole(r, args, count);
  size_t length, wanted_length;
  char *product = text_field(r, answer, "product", ZX_GRANTS_PRODUCT_MAX, &length);
  char *wanted = zx_to_utf8_bytes(r, args[1], &wanted_length);
  ZxValue unlocked = field(r, answer, "unlocked");
  int ok = product && wanted && length == wanted_length &&
           memcmp(product, wanted, length) == 0 && unlocked.type == ZX_BOOLEAN &&
           unlocked.number != 0;
  free(product);
  free(wanted);
  return zx_boolean(ok);
}

/* {"grant":"<token>","expires_at":<unix>} checked for its product family
   at `now`; {grant, expiresAt} or undefined. */
static ZxValue native_parse_grant(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                  size_t count) {
  (void)self;
  double family = zx_check_number(args, count, 1, "grants.parseGrant");
  double now = zx_check_number(args, count, 2, "grants.parseGrant");
  if (family != ZX_GRANTS_PRACTICE && family != ZX_GRANTS_ISLAND) {
    return zx_void();
  }
  ZxValue answer = parse_whole(r, args, count);
  size_t length;
  char *grant = text_field(r, answer, "grant", ZX_GRANTS_TOKEN_MAX, &length);
  double expires;
  ZxValue result = zx_void();
  if (grant && integer_field(r, answer, "expires_at", &expires) &&
      zx_grants_token_valid((ZxGrantsFamily)family, grant, length, expires, now)) {
    static const char *const names[] = {"grant", "expiresAt"};
    ZxValue values[] = {zx_utf8_bytes(r, grant, length), zx_number(expires)};
    result = record(r, names, values, 2);
  }
  free(grant);
  return result;
}

/* The request body naming one product, {"product":"<id>"}. */
static ZxValue native_request_body(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                   size_t count) {
  (void)self;
  if (count < 1 || args[0].type != ZX_STRING) {
    return zx_void();
  }
  size_t length;
  char *product = zx_to_utf8_bytes(r, args[0], &length);
  ZxValue result = zx_void();
  if (product && zx_grants_product_valid(product, length)) {
    char body[ZX_GRANTS_PRODUCT_MAX + 16];
    snprintf(body, sizeof body, "{\"product\":\"%.*s\"}", (int)length, product);
    result = zx_utf8(r, body);
  }
  free(product);
  return result;
}

static ZxValue native_product_valid(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                    size_t count) {
  (void)self;
  if (count < 1 || args[0].type != ZX_STRING) {
    return zx_boolean(0);
  }
  size_t length;
  char *product = zx_to_utf8_bytes(r, args[0], &length);
  int valid = product && zx_grants_product_valid(product, length);
  free(product);
  return zx_boolean(valid);
}

static char *string_argument(ZxRuntime *r, const ZxValue *args, size_t count,
                             size_t index) {
  if (index >= count || args[index].type != ZX_STRING) {
    return NULL;
  }
  size_t length;
  char *text = zx_to_utf8_bytes(r, args[index], &length);
  if (text && memchr(text, '\0', length)) {
    free(text);
    return NULL;
  }
  return text;
}

/* packUrl(base, route, sha256, grant?) → the pack's address or undefined. */
static ZxValue native_pack_url(ZxRuntime *r, ZxValue self, const ZxValue *args,
                               size_t count) {
  (void)self;
  char *base = string_argument(r, args, count, 0);
  char *route = string_argument(r, args, count, 1);
  char *sha256 = string_argument(r, args, count, 2);
  char *grant =
      count > 3 && args[3].type != ZX_VOID ? string_argument(r, args, count, 3) : NULL;
  int with_grant = count > 3 && args[3].type != ZX_VOID;
  char url[ZX_GRANTS_URL_MAX + 1];
  ZxValue result = zx_void();
  if (base && route && sha256 && (!with_grant || grant) &&
      zx_grants_pack_url(url, sizeof url, base, route, sha256, grant)) {
    result = zx_utf8(r, url);
  }
  free(base);
  free(route);
  free(sha256);
  free(grant);
  return result;
}

/* packMatches(bytes, size, sha256) → whether the bytes are that pack. */
static ZxValue native_pack_matches(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                   size_t count) {
  (void)self;
  double size = zx_check_number(args, count, 1, "grants.packMatches");
  char *sha256 = string_argument(r, args, count, 2);
  if (!sha256 || args[0].type != ZX_ARRAY || size < 0 || size != floor(size) ||
      size > 268435456.0) {
    free(sha256);
    return zx_boolean(0);
  }
  const ZxHeap *array = args[0].heap;
  unsigned char *bytes = malloc(array->length ? array->length : 1);
  if (!bytes) {
    zx_error("grants: out of memory");
  }
  int valid = 1;
  for (size_t index = 0; index < array->length && valid; index++) {
    ZxValue item = array->items[index];
    valid = item.type == ZX_NUMBER && item.number >= 0 && item.number <= 255 &&
            item.number == floor(item.number);
    bytes[index] = valid ? (unsigned char)item.number : 0;
  }
  valid = valid && zx_grants_pack_matches(bytes, array->length, (size_t)size, sha256);
  free(bytes);
  free(sha256);
  return zx_boolean(valid);
}

/* A pack catalog, schema 1: {"packs":[{practice, language, voice?, sha256,
   size, product?}]}. Every row must be valid; undefined otherwise. */
static ZxValue native_parse_catalog(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                    size_t count) {
  (void)self;
  ZxValue catalog = parse_whole(r, args, count);
  ZxValue schema = field(r, catalog, "schema");
  ZxValue rows = field(r, catalog, "packs");
  if (schema.type != ZX_NUMBER || schema.number != 1 || rows.type != ZX_ARRAY ||
      rows.heap->length > 512) {
    return zx_void();
  }
  ZxValue *packs = malloc(sizeof *packs * (rows.heap->length ? rows.heap->length : 1));
  if (!packs) {
    zx_error("grants: out of memory");
  }
  int valid = 1;
  for (size_t index = 0; index < rows.heap->length && valid; index++) {
    ZxValue row = rows.heap->items[index];
    size_t practice_length = 0, language_length = 0, voice_length = 0, sha_length = 0,
           product_length = 0;
    char *practice = text_field(r, row, "practice", 32, &practice_length);
    char *language = text_field(r, row, "language", 15, &language_length);
    int has_voice = field(r, row, "voice").type != ZX_VOID;
    char *voice = has_voice ? text_field(r, row, "voice", 7, &voice_length) : NULL;
    char *sha256 = text_field(r, row, "sha256", 64, &sha_length);
    int has_product = field(r, row, "product").type != ZX_VOID;
    char *product = has_product ? text_field(r, row, "product", ZX_GRANTS_PRODUCT_MAX,
                                             &product_length)
                                : NULL;
    double size;
    valid =
        practice && zx_grants_product_valid(practice, practice_length) && language &&
        (language_length == 0 || zx_grants_product_valid(language, language_length)) &&
        (!has_voice || (voice && zx_grants_product_valid(voice, voice_length))) &&
        sha256 && sha_length == 64 && sha256_hex(sha256) &&
        integer_field(r, row, "size", &size) && size > 0 && size <= 268435456.0 &&
        (!has_product || (product && zx_grants_product_valid(product, product_length)));
    if (valid) {
      static const char *const names[] = {"practice", "language", "voice",
                                          "sha256",   "size",     "product"};
      ZxValue values[] = {zx_utf8_bytes(r, practice, practice_length),
                          zx_utf8_bytes(r, language, language_length),
                          zx_utf8_bytes(r, voice ? voice : "", voice_length),
                          zx_utf8_bytes(r, sha256, sha_length),
                          zx_number(size),
                          zx_utf8_bytes(r, product ? product : "", product_length)};
      packs[index] = record(r, names, values, 6);
    }
    free(practice);
    free(language);
    free(voice);
    free(sha256);
    free(product);
  }
  ZxValue result = valid ? zx_array(r, packs, rows.heap->length) : zx_void();
  free(packs);
  return result;
}

void zx_grants_register(ZxRuntime *r, void *host) {
  (void)host;
  zx_register_native(r, "grants.productValid", native_product_valid);
  zx_register_native(r, "grants.requestBody", native_request_body);
  zx_register_native(r, "grants.parsePrices", native_parse_prices);
  zx_register_native(r, "grants.parseUnlocks", native_parse_unlocks);
  zx_register_native(r, "grants.parsePurchase", native_parse_purchase);
  zx_register_native(r, "grants.parseGrant", native_parse_grant);
  zx_register_native(r, "grants.packUrl", native_pack_url);
  zx_register_native(r, "grants.packMatches", native_pack_matches);
  zx_register_native(r, "grants.parseCatalog", native_parse_catalog);
}
