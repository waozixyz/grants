/* Paid content checks and the node's answers, as the released Breeze and
   Shovey clients read them (legacy apps/breeze src/storage/practice_unlocks.zi,
   src/practices/practice_downloads.zi and games/shovey src/island_*.zi). */

#include "grants.h"
#include "pack.h"
#include "host.h" /* ziran/json, a native dependency in native.json */
#include "zx/runtime.h"
#include "zx/sha256.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ISLAND_TOKEN_MIN = 88, PRACTICE_TOKEN_MIN = 16 };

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

int zx_grants_owner_valid(const char *owner, size_t length) {
  if (!owner || length != 64) {
    return 0;
  }
  for (size_t at = 0; at < length; at++) {
    if (!((owner[at] >= '0' && owner[at] <= '9') || (owner[at] >= 'a' && owner[at] <= 'f'))) {
      return 0;
    }
  }
  return 1;
}

static int whole(double value) {
  return isfinite(value) && value == floor(value) && fabs(value) <= units_max;
}

int zx_grants_price_valid(double price_units, double regular_price_units,
                          double trial_until) {
  return whole(price_units) && whole(regular_price_units) && whole(trial_until) &&
         price_units > 0 && regular_price_units >= price_units;
}

int zx_grants_grant_reusable(double expires_at, double now) {
  return isfinite(expires_at) && isfinite(now) &&
         expires_at > now + ZX_GRANTS_REUSE_MARGIN;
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
      length > ZX_GRANTS_TOKEN_MAX || expires_at > now + ZX_GRANTS_ISLAND_LIFETIME) {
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

/* A loopback node for local development, "http://127.0.0.1:<port>" or
   "http://localhost:<port>". */
static int loopback_valid(const char *base) {
  const char *rest = NULL;
  if (strncmp(base, "http://127.0.0.1", 16) == 0 ||
      strncmp(base, "http://localhost", 16) == 0) {
    rest = base + 16;
  }
  if (!rest) {
    return 0;
  }
  if (*rest == '\0') {
    return 1;
  }
  if (*rest != ':' || rest[1] == '\0' || strlen(rest + 1) > 5) {
    return 0;
  }
  for (const char *digit = rest + 1; *digit; digit++) {
    if (*digit < '0' || *digit > '9') {
      return 0;
    }
  }
  int port = atoi(rest + 1);
  return port > 0 && port <= 65535;
}

/* A node origin: "https://" then a host of [a-z0-9.-], without path,
   query, credentials or port, or a loopback node. */
static int origin_valid(const char *base) {
  if (!base) {
    return 0;
  }
  if (loopback_valid(base)) {
    return 1;
  }
  if (strncmp(base, "https://", 8) != 0) {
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

static uint32_t word_at(const unsigned char *bytes) {
  return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 |
         (uint32_t)bytes[3] << 24;
}

int zx_grants_image_matches(const unsigned char *bytes, size_t length, size_t size,
                            const char *sha256) {
  if (!bytes || length < 16 || memcmp(bytes, "ZX01", 4) != 0) {
    return 0;
  }
  uint32_t revision = word_at(bytes + 4);
  uint32_t features = word_at(bytes + 12);
  /* Older images use zero. Compact code, blocks and text (7) may also
     include parent (16) and source line (32) sections. */
  if (features != 0 && (features & ~(16u | 32u)) != 7u) {
    return 0;
  }
  return (revision == 1 || revision == 2) && word_at(bytes + 8) == length &&
         zx_grants_pack_matches(bytes, length, size, sha256);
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
  /* The json module's raw reader reports a malformed answer instead of raising. */
  ZiranJsonHostResult parsed = ziran_json_host_read(r, args[0]);
  return parsed.error ? zx_void() : parsed.value;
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
        integer_field(r, row, "price_units", &price) &&
        integer_field(r, row, "regular_price_units", &regular) &&
        integer_field(r, row, "trial_until", &trial) &&
        zx_grants_price_valid(price, regular, trial)) {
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

/* Legacy nodes omit this extension. A malformed extension must never enable
   spending, but it need not interrupt unrelated course downloads. */
static ZxValue practice_entitlements(ZxRuntime *r, ZxValue answer, int ember) {
  double total;
  ZxValue spends = field(r, answer, "star_spends");
  if (!integer_field(r, answer, "purchased_stars", &total) || total < 0 ||
      spends.type != ZX_OBJECT) {
    return zx_void();
  }
  static const char *const products[] = {"practice.tidal", "practice.orbit", "practice.bloom"};
  static const int limits[] = {60, 100, 120};
  static const char *const names[] = {"ember", "purchasedStars", "tidal", "orbit", "bloom"};
  ZxValue values[5] = {zx_boolean(ember), zx_number(total)};
  double remaining = total;
  size_t entries = 0;
  for (size_t i = 0; i < 3; i++) {
    double amount = 0;
    if (field(r, spends, products[i]).type != ZX_VOID) {
      if (!integer_field(r, spends, products[i], &amount) || amount <= 0 ||
          amount > limits[i] || amount > remaining) {
        return zx_void();
      }
      remaining -= amount;
      entries++;
    }
    values[i + 2] = zx_number(amount);
  }
  return entries == spends.heap->length ? record(r, names, values, 5) : zx_void();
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
  int ember = 0;
  size_t kept = 0;
  for (size_t index = 0; index < unlocks.heap->length; index++) {
    size_t length;
    char *product = text_field(r, unlocks.heap->items[index], "product",
                               ZX_GRANTS_PRODUCT_MAX, &length);
    if (product && zx_grants_product_valid(product, length)) {
      ember = ember || strcmp(product, "practice.ember") == 0;
      owned[kept++] = zx_utf8_bytes(r, product, length);
    }
    free(product);
  }
  static const char *const names[] = {"owned", "prices", "practice"};
  ZxValue values[] = {zx_array(r, owned, kept), rows, practice_entitlements(r, answer, ember)};
  free(owned);
  return record(r, names, values, values[2].type == ZX_OBJECT ? 3 : 2);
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

static unsigned char *byte_array(ZxValue value, size_t *length);

/* Downloaded bytes as a number array (TypeScript) or a Lua byte string. A
   Lua string is borrowed; *owned says whether the caller frees the bytes.
   NULL for anything else, or for an array item that is not a byte. */
static const unsigned char *bytes_argument(ZxRuntime *r, ZxValue value, size_t *length,
                                           unsigned char **owned) {
  *owned = NULL;
  if (value.type == ZX_STRING) {
    const char *view = zx_byte_view(r, value);
    if (!view || value.heap->length > ZX_PACK_BYTES_MAX) {
      return NULL;
    }
    *length = value.heap->length;
    return (const unsigned char *)view;
  }
  *owned = byte_array(value, length);
  return *owned;
}

typedef int (*BytesCheck)(const unsigned char *, size_t, size_t, const char *);

static ZxValue check_bytes(ZxRuntime *r, const ZxValue *args, size_t count,
                           const char *name, BytesCheck check) {
  double size = zx_check_number(args, count, 1, name);
  char *sha256 = string_argument(r, args, count, 2);
  size_t length = 0;
  unsigned char *owned = NULL;
  const unsigned char *bytes =
      sha256 && size >= 0 && size == floor(size) && size <= ZX_PACK_BYTES_MAX
          ? bytes_argument(r, args[0], &length, &owned)
          : NULL;
  int valid = bytes && check(bytes, length, (size_t)size, sha256);
  free(owned);
  free(sha256);
  return zx_boolean(valid);
}

/* packMatches(bytes, size, sha256) → whether the bytes are that pack. */
static ZxValue native_pack_matches(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                   size_t count) {
  (void)self;
  return check_bytes(r, args, count, "grants.packMatches", zx_grants_pack_matches);
}

/* imageMatches(bytes, size, sha256) → whether the bytes are that ZX01 image. */
static ZxValue native_image_matches(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                    size_t count) {
  (void)self;
  return check_bytes(r, args, count, "grants.imageMatches", zx_grants_image_matches);
}

/* byteString(bytes) → a downloaded byte array as one byte string, so a Lua
   caller can keep and join chunks without copying them byte by byte. */
static ZxValue native_byte_string(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                  size_t count) {
  (void)self;
  size_t length = 0;
  unsigned char *bytes = count >= 1 ? byte_array(args[0], &length) : NULL;
  if (!bytes) {
    return zx_void();
  }
  ZxValue text = zx_byte_string(r, (const char *)bytes, length);
  free(bytes);
  return text;
}

/* grantReusable(expiresAt, now) → whether a grant may be used again. */
static ZxValue native_grant_reusable(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                     size_t count) {
  (void)r;
  (void)self;
  return zx_boolean(count >= 2 && args[0].type == ZX_NUMBER &&
                    args[1].type == ZX_NUMBER &&
                    zx_grants_grant_reusable(args[0].number, args[1].number));
}

static int number_field(ZxRuntime *r, ZxValue object, const char *name, double *out) {
  ZxValue value = field(r, object, name);
  if (value.type != ZX_NUMBER) {
    return 0;
  }
  *out = value.number;
  return 1;
}

/* shownPrice(price, now) → {units, regularUnits}: what Practice shows for a
   product. Without a usable price from the node it is 100 Dew. During an
   offer (trialUntil after now) with a higher regular price, regularUnits
   is that regular price; otherwise it equals units. */
static ZxValue native_shown_price(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                  size_t count) {
  (void)self;
  double now = zx_check_number(args, count, 1, "grants.shownPrice");
  double price = ZX_GRANTS_PRACTICE_SHOWN_UNITS, regular = price, trial = 0;
  if (!number_field(r, args[0], "priceUnits", &price) ||
      !number_field(r, args[0], "regularPriceUnits", &regular) ||
      !number_field(r, args[0], "trialUntil", &trial) ||
      !zx_grants_price_valid(price, regular, trial)) {
    price = regular = ZX_GRANTS_PRACTICE_SHOWN_UNITS;
    trial = 0;
  }
  if (!(trial > now) || !(regular > price)) {
    regular = price;
  }
  static const char *const names[] = {"units", "regularUnits"};
  ZxValue values[] = {zx_number(price), zx_number(regular)};
  return record(r, names, values, 2);
}

/* ownershipRecord(accountId, owned) → Practice's offline ownership cache,
   {"account_id":"<64 hex>","taichi":<bool>}, or undefined for a bad id. */
static ZxValue native_ownership_record(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                       size_t count) {
  (void)self;
  char *account = string_argument(r, args, count, 0);
  ZxValue result = zx_void();
  if (account && zx_grants_owner_valid(account, strlen(account)) && count >= 2 &&
      args[1].type == ZX_BOOLEAN) {
    char text[128];
    snprintf(text, sizeof text, "{\"account_id\":\"%s\",\"taichi\":%s}", account,
             args[1].number != 0 ? "true" : "false");
    result = zx_utf8(r, text);
  }
  free(account);
  return result;
}

/* parseOwnership(text, accountId) → the cached ownership of that account,
   or undefined when the cache is missing, malformed or another account's.
   It only shows state offline; it never authorizes a download. */
static ZxValue native_parse_ownership(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                      size_t count) {
  (void)self;
  char *wanted = string_argument(r, args, count, 1);
  ZxValue cache = parse_whole(r, args, count);
  size_t length = 0;
  char *account = text_field(r, cache, "account_id", 64, &length);
  ZxValue taichi = field(r, cache, "taichi");
  ZxValue result = zx_void();
  if (wanted && account && zx_grants_owner_valid(account, length) &&
      strcmp(account, wanted) == 0 && taichi.type == ZX_BOOLEAN) {
    result = zx_boolean(taichi.number != 0);
  }
  free(account);
  free(wanted);
  return result;
}

/* A short status word such as "done" or "pending"; NULL otherwise. */
static char *status_field(ZxRuntime *r, ZxValue answer) {
  size_t length = 0;
  char *status = text_field(r, answer, "status", 32, &length);
  for (size_t at = 0; status && at < length; at++) {
    if (!((status[at] >= 'a' && status[at] <= 'z') || status[at] == '_')) {
      free(status);
      return NULL;
    }
  }
  return status;
}

/* The owner an Island status names: 64 lowercase hex characters, and only
   while the status is neither "signin" nor "unowned". Owned by the caller;
   "" when there is none. */
static char *island_owner(ZxRuntime *r, ZxValue answer, const char *status) {
  size_t length = 0;
  char *owner = text_field(r, answer, "owner", 64, &length);
  if (!owner || !zx_grants_owner_valid(owner, length) ||
      (status && (strcmp(status, "signin") == 0 || strcmp(status, "unowned") == 0))) {
    free(owner);
    owner = calloc(1, 1);
    if (!owner) {
      zx_error("grants: out of memory");
    }
  }
  return owner;
}

/* islandStatus(json) → {owner, status, islandOwned, connected} from the Dew
   service's status answer, {owner, status, island_owned, connected}. The
   owner is "" unless it is 64 lowercase hex and the status is neither
   "signin" nor "unowned"; islandOwned needs that owner. Undefined when the
   answer is not an object. */
static ZxValue native_island_status(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                    size_t count) {
  (void)self;
  ZxValue answer = parse_whole(r, args, count);
  if (answer.type != ZX_OBJECT) {
    return zx_void();
  }
  char *status = status_field(r, answer);
  char *owner = island_owner(r, answer, status);
  ZxValue owned = field(r, answer, "island_owned");
  ZxValue connected = field(r, answer, "connected");
  static const char *const names[] = {"owner", "status", "islandOwned", "connected"};
  ZxValue values[] = {
      zx_utf8(r, owner), zx_utf8(r, status ? status : ""),
      zx_boolean(owner[0] != '\0' && owned.type == ZX_BOOLEAN && owned.number != 0),
      zx_boolean(connected.type == ZX_BOOLEAN && connected.number != 0)};
  free(status);
  free(owner);
  return record(r, names, values, 4);
}

/* islandGrant(json, owner, now) → {grant, expiresAt, origin} for a usable
   Island grant answer, {status, owner, product, grant, expires_at, origin}:
   status "done", product "shovey.island", the same owner as `owner` (64
   lowercase hex), an Island token valid at `now`, and the origin of the
   node that issued it, the only node where the grant opens the package.
   Undefined otherwise. */
static ZxValue native_island_grant(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                   size_t count) {
  (void)self;
  double now = zx_check_number(args, count, 2, "grants.islandGrant");
  char *wanted = string_argument(r, args, count, 1);
  ZxValue answer = parse_whole(r, args, count);
  char *status = status_field(r, answer);
  char *owner = island_owner(r, answer, status);
  size_t product_length = 0, length = 0;
  char *product = text_field(r, answer, "product", ZX_GRANTS_PRODUCT_MAX, &product_length);
  char *grant = text_field(r, answer, "grant", ZX_GRANTS_TOKEN_MAX, &length);
  size_t origin_length = 0;
  char *origin = text_field(r, answer, "origin", 300, &origin_length);
  double expires;
  ZxValue result = zx_void();
  if (wanted && origin && origin_valid(origin) && status && strcmp(status, "done") == 0 &&
      owner[0] != '\0' &&
      strcmp(owner, wanted) == 0 && product && strcmp(product, "shovey.island") == 0 &&
      grant && integer_field(r, answer, "expires_at", &expires) &&
      zx_grants_token_valid(ZX_GRANTS_ISLAND, grant, length, expires, now)) {
    static const char *const names[] = {"grant", "expiresAt", "origin"};
    ZxValue values[] = {zx_utf8_bytes(r, grant, length), zx_number(expires),
                        zx_utf8_bytes(r, origin, origin_length)};
    result = record(r, names, values, 3);
  }
  free(wanted);
  free(origin);
  free(status);
  free(owner);
  free(product);
  free(grant);
  return result;
}

/* ownerValid(text) → whether it is an account id, 64 lowercase hex. */
static ZxValue native_owner_valid(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                  size_t count) {
  (void)self;
  char *owner = string_argument(r, args, count, 0);
  int valid = owner && zx_grants_owner_valid(owner, strlen(owner));
  free(owner);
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

/* --- Node calls ------------------------------------------------------------------ */

/* The account calls of the released unlock client. */
typedef enum { ACTION_READ, ACTION_BALANCE, ACTION_BUY, ACTION_GRANT, ACTION_UNKNOWN } Action;

static Action action_of(ZxRuntime *r, ZxValue value) {
  size_t length;
  char *text = value.type == ZX_STRING ? zx_to_utf8_bytes(r, value, &length) : NULL;
  Action action = ACTION_UNKNOWN;
  if (text && strcmp(text, "read") == 0) {
    action = ACTION_READ;
  } else if (text && strcmp(text, "balance") == 0) {
    action = ACTION_BALANCE;
  } else if (text && strcmp(text, "buy") == 0) {
    action = ACTION_BUY;
  } else if (text && strcmp(text, "grant") == 0) {
    action = ACTION_GRANT;
  }
  free(text);
  return action;
}

/* The product has already passed the restricted product-name alphabet. */
static ZxValue confirmed_body(ZxRuntime *r, ZxValue name, ZxValue confirmation) {
  if (confirmation.type != ZX_OBJECT) {
    return zx_void();
  }
  double units, stars;
  int spend = field(r, confirmation, "spendStars").type != ZX_VOID;
  int pack = field(r, confirmation, "expectedStars").type != ZX_VOID;
  if (spend) {
    if (pack || field(r, confirmation, "expectedUnits").type != ZX_VOID ||
        !integer_field(r, confirmation, "spendStars", &stars) || stars <= 0) {
      return zx_void();
    }
  } else if (!integer_field(r, confirmation, "expectedUnits", &units) || units <= 0 ||
             (pack && (!integer_field(r, confirmation, "expectedStars", &stars) || stars < 0))) {
    return zx_void();
  }
  size_t length;
  char *product = zx_to_utf8_bytes(r, name, &length);
  if (!product) {
    return zx_void();
  }
  char body[ZX_GRANTS_PRODUCT_MAX + 112];
  if (spend) {
    snprintf(body, sizeof body, "{\"product\":\"%s\",\"spend_stars\":%.0f}", product, stars);
  } else if (pack) {
    snprintf(body, sizeof body, "{\"product\":\"%s\",\"expected_units\":%.0f,\"expected_stars\":%.0f}",
             product, units, stars);
  } else {
    snprintf(body, sizeof body, "{\"product\":\"%s\",\"expected_units\":%.0f}", product, units);
  }
  free(product);
  return zx_utf8(r, body);
}

/* unlockRequest(action, product) → the Mesh account request: "read" is
   GET /api/v1/unlocks (its answer carries the price list, so up to 4096
   bytes), "buy" POST /api/v1/unlocks and "grant" POST
   /api/v1/unlocks/grant, both with {"product":...}. */
static ZxValue native_unlock_request(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                     size_t count) {
  if (count < 2) {
    return zx_void();
  }
  Action action = action_of(r, args[0]);
  ZxValue body = native_request_body(r, self, args + 1, 1);
  if (count > 2 && args[2].type != ZX_VOID) {
    if (action != ACTION_BUY || body.type != ZX_STRING) {
      return zx_void();
    }
    body = confirmed_body(r, args[1], args[2]);
  }
  if (action == ACTION_UNKNOWN || body.type != ZX_STRING) {
    return zx_void();
  }
  static const char *const names[] = {"method", "path", "body", "maxBytes"};
  if (action == ACTION_READ || action == ACTION_BALANCE) {
    const char *path = action == ACTION_BALANCE ? "/api/v1/storage/plan" : "/api/v1/unlocks";
    ZxValue values[] = {zx_utf8(r, "GET"), zx_utf8(r, path), zx_utf8(r, ""), zx_number(4096)};
    return record(r, names, values, 4);
  }
  ZxValue values[] = {
      zx_utf8(r, "POST"),
      zx_utf8(r, action == ACTION_BUY ? "/api/v1/unlocks" : "/api/v1/unlocks/grant"),
      body, zx_number(1023)};
  return record(r, names, values, 4);
}

static ZxValue outcome(ZxRuntime *r, const char *state) {
  static const char *const names[] = {"state"};
  ZxValue values[] = {zx_utf8(r, state)};
  return record(r, names, values, 1);
}

static int text_is(ZxRuntime *r, ZxValue value, const char *expected) {
  size_t length;
  char *text = value.type == ZX_STRING ? zx_to_utf8_bytes(r, value, &length) : NULL;
  int same = text && length == strlen(expected) && memcmp(text, expected, length) == 0;
  free(text);
  return same;
}

/* unlockOutcome(action, product, result, family, now) maps a Mesh account
   request result to what the released client did with it:
   pending; signin when the account or its session cannot be used;
   offline for a transport failure; insufficient for 402 on a purchase;
   refused for 403 on a grant (the account does not own the product);
   failed for any other answer; otherwise owned {owned, prices},
   unlocked, or granted {grant, expiresAt}. */
static ZxValue native_unlock_outcome(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                     size_t count) {
  if (count < 5) {
    return outcome(r, "failed");
  }
  Action action = action_of(r, args[0]);
  ZxValue result = args[2];
  ZxValue state = field(r, result, "state");
  if (action == ACTION_UNKNOWN || state.type != ZX_STRING) {
    return outcome(r, "failed");
  }
  if (text_is(r, state, "pending")) {
    return outcome(r, "pending");
  }
  if (text_is(r, state, "cancelled")) {
    return outcome(r, "cancelled");
  }
  if (text_is(r, state, "error")) {
    ZxValue code = field(r, result, "code");
    ZxValue status = field(r, result, "status");
    double code_number = code.type == ZX_NUMBER ? code.number : 0;
    double status_number = status.type == ZX_NUMBER ? status.number : 0;
    ZxValue transport = field(r, result, "transport");
    int transport_error = transport.type == ZX_STRING && transport.heap->length > 0;
    /* A challenge or request that got no answer: the device is offline. */
    if ((code_number == 4 || code_number == 6) && status_number == 0 &&
        transport_error) {
      return outcome(r, "offline");
    }
    /* The account, its signer, its login or its two-factor step. */
    if (code_number == 2 || code_number == 5 || code_number == 7 || code_number == 8) {
      return outcome(r, "signin");
    }
    if (action == ACTION_BUY && status_number == 402) {
      return outcome(r, "insufficient");
    }
    if (action == ACTION_GRANT && status_number == 403) {
      return outcome(r, "refused");
    }
    return outcome(r, "failed");
  }
  ZxValue body = field(r, result, "body");
  if (!text_is(r, state, "ready") || body.type != ZX_STRING) {
    return outcome(r, "failed");
  }
  if (action == ACTION_BALANCE) {
    ZxValue answer = parse_whole(r, &body, 1);
    size_t length = 0;
    char *owner = text_field(r, answer, "account_id", 64, &length);
    int matches = owner && zx_grants_owner_valid(owner, length) &&
                  text_is(r, field(r, field(r, result, "scope"), "accountId"), owner);
    free(owner);
    double scale, units;
    if (!matches || !text_is(r, field(r, answer, "asset_id"), "waozi:token") ||
        !integer_field(r, answer, "units_per_dew", &scale) || scale != 1000000 ||
        !integer_field(r, field(r, answer, "plan"), "balance", &units) || units < 0) {
      return outcome(r, "failed");
    }
    static const char *const names[] = {"state", "units"};
    ZxValue values[] = {zx_utf8(r, "balance"), zx_number(units)};
    return record(r, names, values, 2);
  }
  if (action == ACTION_READ) {
    ZxValue unlocks = native_parse_unlocks(r, self, &body, 1);
    if (unlocks.type != ZX_OBJECT) {
      return outcome(r, "failed");
    }
    ZxValue owned_list = field(r, unlocks, "owned");
    int owned = 0, ember = 0;
    size_t wanted = 0;
    char *expected =
        args[1].type == ZX_STRING ? zx_to_utf8_bytes(r, args[1], &wanted) : NULL;
    for (size_t index = 0; expected && index < owned_list.heap->length; index++) {
      size_t length;
      char *product = zx_to_utf8_bytes(r, owned_list.heap->items[index], &length);
      ember = ember || (product && strcmp(product, "practice.ember") == 0);
      owned = owned ||
              (product && length == wanted && memcmp(product, expected, length) == 0);
      free(product);
    }
    free(expected);
    static const char *const names[] = {"state", "owned", "prices", "practice"};
    ZxValue values[] = {zx_utf8(r, "owned"), zx_boolean(owned),
                        field(r, unlocks, "prices"), field(r, unlocks, "practice")};
    /* Ember is a permanent unlock even if the separate star ledger is unavailable. */
    if (ember && values[3].type != ZX_OBJECT) {
      static const char *const partial[] = {"state", "owned", "prices", "emberOwned"};
      values[3] = zx_boolean(1);
      return record(r, partial, values, 4);
    }
    return record(r, names, values, values[3].type == ZX_OBJECT ? 4 : 3);
  }
  if (action == ACTION_BUY) {
    ZxValue purchase_args[] = {body, args[1]};
    ZxValue unlocked = native_parse_purchase(r, self, purchase_args, 2);
    return outcome(r, unlocked.number != 0 ? "unlocked" : "failed");
  }
  ZxValue grant_args[] = {body, args[3], args[4]};
  ZxValue grant = native_parse_grant(r, self, grant_args, 3);
  if (grant.type != ZX_OBJECT) {
    return outcome(r, "failed");
  }
  static const char *const names[] = {"state", "grant", "expiresAt"};
  ZxValue values[] = {zx_utf8(r, "granted"), field(r, grant, "grant"),
                      field(r, grant, "expiresAt")};
  return record(r, names, values, 3);
}

/* pricesRequest(origin) → the public price list request for ziran/http:
   GET <origin>/api/v1/unlocks/products, as the released client asked it. */
static ZxValue native_prices_request(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                     size_t count) {
  (void)self;
  char *origin = string_argument(r, args, count, 0);
  ZxValue result = zx_void();
  if (origin && origin_valid(origin) && strlen(origin) < 300) {
    char url[400];
    snprintf(url, sizeof url, "%s/api/v1/unlocks/products", origin);
    static const char *const header_names[] = {"name", "value"};
    ZxValue header_values[] = {zx_utf8(r, "Accept"), zx_utf8(r, "application/json")};
    ZxValue header = record(r, header_names, header_values, 2);
    static const char *const names[] = {"method", "url",     "headers",
                                        "body",   "timeout", "maxBytes"};
    ZxValue values[] = {zx_utf8(r, "GET"), zx_utf8(r, url),  zx_array(r, &header, 1),
                        zx_utf8(r, ""),    zx_number(15000), zx_number(2048)};
    result = record(r, names, values, 6);
  }
  free(origin);
  return result;
}

/* --- Packs --------------------------------------------------------------------- */

/* The bytes of a number array, owned by the caller; NULL when an item is
   not a byte. */
static unsigned char *byte_array(ZxValue value, size_t *length) {
  if (value.type != ZX_ARRAY || value.heap->length > ZX_PACK_BYTES_MAX) {
    return NULL;
  }
  const ZxHeap *array = value.heap;
  unsigned char *bytes = malloc(array->length ? array->length : 1);
  if (!bytes) {
    zx_error("grants: out of memory");
  }
  for (size_t index = 0; index < array->length; index++) {
    ZxValue item = array->items[index];
    if (item.type != ZX_NUMBER || item.number < 0 || item.number > 255 ||
        item.number != floor(item.number)) {
      free(bytes);
      return NULL;
    }
    bytes[index] = (unsigned char)item.number;
  }
  *length = array->length;
  return bytes;
}

/* packFiles(bytes) → {ok: true, files: [{name, size}]} or {ok: false,
   error}: the files of a pack whose container and identities check. */
static ZxValue native_pack_files(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                 size_t count) {
  (void)self;
  size_t length = 0;
  unsigned char *bytes = count ? byte_array(args[0], &length) : NULL;
  char error[256] = "pack is not a byte array";
  ZxPack *pack = bytes ? zx_pack_open(bytes, length, error, sizeof error) : NULL;
  if (!pack) {
    free(bytes);
    static const char *const names[] = {"ok", "error"};
    ZxValue values[] = {zx_boolean(0), zx_utf8(r, error)};
    return record(r, names, values, 2);
  }
  ZxValue *files = malloc(sizeof *files * (pack->file_count ? pack->file_count : 1));
  if (!files) {
    zx_error("grants: out of memory");
  }
  for (size_t index = 0; index < pack->file_count; index++) {
    static const char *const names[] = {"name", "size"};
    ZxValue values[] = {zx_utf8_bytes(r, (const char *)pack->files[index].name,
                                      pack->files[index].name_length),
                        zx_number((double)pack->files[index].data_length)};
    files[index] = record(r, names, values, 2);
  }
  static const char *const names[] = {"ok", "files"};
  ZxValue values[] = {zx_boolean(1), zx_array(r, files, pack->file_count)};
  free(files);
  zx_pack_close(pack);
  free(bytes);
  return record(r, names, values, 2);
}

static ZxValue file_bytes(ZxRuntime *r, const ZxPackFile *file) {
  if (!file) {
    return zx_void();
  }
  ZxValue *items = malloc(sizeof *items * (file->data_length ? file->data_length : 1));
  if (!items) {
    zx_error("grants: out of memory");
  }
  for (size_t index = 0; index < file->data_length; index++) {
    items[index] = zx_number(file->data[index]);
  }
  ZxValue result = zx_array(r, items, file->data_length);
  free(items);
  return result;
}

/* packFile(bytes, name) → that file's bytes, or undefined. */
static ZxValue native_pack_file(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                size_t count) {
  (void)self;
  size_t length = 0;
  unsigned char *bytes = count > 1 ? byte_array(args[0], &length) : NULL;
  char *name = string_argument(r, args, count, 1);
  ZxPack *pack = bytes && name ? zx_pack_open(bytes, length, NULL, 0) : NULL;
  const ZxPackFile *file = pack ? zx_pack_find(pack, name) : NULL;
  ZxValue result = file_bytes(r, file);
  zx_pack_close(pack);
  free(bytes);
  free(name);
  return result;
}

typedef struct {
  unsigned char *bytes;
  ZxPack *pack;
  size_t length;
} OpenPack;

static void close_pack(OpenPack *opened) {
  zx_pack_close(opened->pack);
  free(opened->bytes);
  opened->pack = NULL;
  opened->bytes = NULL;
  opened->length = 0;
}

static void finalize_pack(void *data) {
  OpenPack *opened = data;
  close_pack(opened);
  free(opened);
}

static const ZxClass open_pack_class = {.name = "Authenticated pack",
                                        .finalize = finalize_pack};

static ZxValue opened_file(ZxRuntime *r, ZxValue self, const ZxValue *args,
                           size_t count) {
  OpenPack *opened = zx_userdata_data(self.heap->items[0], &open_pack_class);
  char *name = string_argument(r, args, count, 0);
  const ZxPackFile *file =
      opened->pack && name ? zx_pack_find(opened->pack, name) : NULL;
  ZxValue result = file_bytes(r, file);
  free(name);
  return result;
}

static ZxValue opened_close(ZxRuntime *r, ZxValue self, const ZxValue *args,
                            size_t count) {
  (void)r;
  (void)args;
  (void)count;
  close_pack(zx_userdata_data(self.heap->items[0], &open_pack_class));
  return zx_void();
}

static ZxValue opened_part(ZxRuntime *r, ZxValue self, const ZxValue *args,
                           size_t count) {
  OpenPack *opened = zx_userdata_data(self.heap->items[0], &open_pack_class);
  if (!opened->pack || count < 2 || args[0].type != ZX_NUMBER ||
      args[1].type != ZX_NUMBER || args[0].number < 0 || args[1].number < 0 ||
      args[1].number > 1048576 || args[0].number > opened->length ||
      args[1].number > opened->length - args[0].number ||
      args[0].number != floor(args[0].number) ||
      args[1].number != floor(args[1].number)) {
    return zx_void();
  }
  ZxPackFile window = {.data = opened->bytes + (size_t)args[0].number,
                       .data_length = (size_t)args[1].number};
  return file_bytes(r, &window);
}

/* The handle of an authenticated pack. It takes ownership of BYTES, which
   PACK points into; without a pack the bytes are released. */
static ZxValue opened_pack(ZxRuntime *r, unsigned char *bytes, size_t length,
                           ZxPack *pack) {
  OpenPack *opened = pack ? calloc(1, sizeof *opened) : NULL;
  if (!opened) {
    zx_pack_close(pack);
    free(bytes);
    return zx_void();
  }
  opened->bytes = bytes;
  opened->pack = pack;
  opened->length = length;
  ZxValue state = zx_userdata(r, &open_pack_class, opened, zx_void());
  static const char *const names[] = {"file", "part", "close"};
  ZxValue methods[] = {zx_native_closure(r, opened_file, &state, 1),
                       zx_native_closure(r, opened_part, &state, 1),
                       zx_native_closure(r, opened_close, &state, 1)};
  return record(r, names, methods, 3);
}

static ZxValue native_open_pack(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                size_t count) {
  (void)self;
  if (count < 3 || args[1].type != ZX_NUMBER || args[1].number <= 0 ||
      args[1].number > ZX_PACK_BYTES_MAX || args[1].number != floor(args[1].number)) {
    return zx_void();
  }
  size_t length = 0;
  unsigned char *bytes = NULL;
  if (args[0].type == ZX_OBJECT) {
    /* Keep the same ownership as downloaded archives without expanding a
       binary resource to one VM value per byte. */
    ZxValue index = zx_get(r, args[0], zx_utf8(r, "__ziranResource"));
    if (index.type != ZX_NUMBER || index.number < 0 ||
        index.number >= r->program.resource_count ||
        index.number != floor(index.number)) {
      return zx_void();
    }
    const ZxResource *resource = &r->program.resources[(uint32_t)index.number];
    if (resource->length != (size_t)args[1].number) {
      return zx_void();
    }
    length = resource->length;
    bytes = malloc(length);
    if (bytes) {
      memcpy(bytes, resource->bytes, length);
    }
  } else {
    bytes = byte_array(args[0], &length);
  }
  char *sha256 = string_argument(r, args, count, 2);
  ZxPack *pack =
      bytes && sha256 &&
              zx_grants_pack_matches(bytes, length, (size_t)args[1].number, sha256)
          ? zx_pack_open(bytes, length, NULL, 0)
          : NULL;
  free(sha256);
  return opened_pack(r, bytes, length, pack);
}

typedef struct {
  unsigned char *bytes;
  size_t size, used;
  char sha256[65];
} PackBuffer;

static void clear_buffer(PackBuffer *buffer) {
  free(buffer->bytes);
  buffer->bytes = NULL;
}

static void finalize_buffer(void *data) {
  clear_buffer(data);
  free(data);
}

static const ZxClass buffer_class = {.name = "Catalog pack buffer",
                                     .finalize = finalize_buffer};

static ZxValue buffer_append(ZxRuntime *r, ZxValue self, const ZxValue *args,
                             size_t count) {
  (void)r;
  PackBuffer *buffer = zx_userdata_data(self.heap->items[0], &buffer_class);
  int valid = buffer->bytes && count && args[0].type == ZX_ARRAY;
  const ZxHeap *chunk = valid ? args[0].heap : NULL;
  valid =
      valid && chunk->length <= 1048576 && chunk->length <= buffer->size - buffer->used;
  for (size_t i = 0; valid && i < chunk->length; i++) {
    ZxValue byte = chunk->items[i];
    valid = byte.type == ZX_NUMBER && byte.number >= 0 && byte.number <= 255 &&
            byte.number == floor(byte.number);
    if (valid) {
      buffer->bytes[buffer->used++] = (unsigned char)byte.number;
    }
  }
  if (!valid) {
    clear_buffer(buffer);
  }
  return zx_boolean(valid);
}

static ZxValue buffer_close(ZxRuntime *r, ZxValue self, const ZxValue *args,
                            size_t count) {
  (void)r;
  (void)args;
  (void)count;
  clear_buffer(zx_userdata_data(self.heap->items[0], &buffer_class));
  return zx_void();
}

static ZxValue buffer_finish(ZxRuntime *r, ZxValue self, const ZxValue *args,
                             size_t count) {
  (void)args;
  (void)count;
  PackBuffer *buffer = zx_userdata_data(self.heap->items[0], &buffer_class);
  ZxPack *pack = buffer->bytes && zx_grants_pack_matches(buffer->bytes, buffer->used,
                                                         buffer->size, buffer->sha256)
                     ? zx_pack_open(buffer->bytes, buffer->used, NULL, 0)
                     : NULL;
  ZxPackFile all = {.data = buffer->bytes, .data_length = buffer->used};
  ZxValue result = pack ? file_bytes(r, &all) : zx_void();
  zx_pack_close(pack);
  clear_buffer(buffer);
  return result;
}

/* Checks the assembled bytes like finish(), then opens them in place. The
   archive keeps the buffer's storage, so a large pack is never copied into
   one VM value per byte. */
static ZxValue buffer_archive(ZxRuntime *r, ZxValue self, const ZxValue *args,
                              size_t count) {
  (void)args;
  (void)count;
  PackBuffer *buffer = zx_userdata_data(self.heap->items[0], &buffer_class);
  ZxPack *pack = buffer->bytes && zx_grants_pack_matches(buffer->bytes, buffer->used,
                                                         buffer->size, buffer->sha256)
                     ? zx_pack_open(buffer->bytes, buffer->used, NULL, 0)
                     : NULL;
  if (!pack) {
    clear_buffer(buffer);
    return zx_void();
  }
  unsigned char *bytes = buffer->bytes;
  buffer->bytes = NULL;
  return opened_pack(r, bytes, buffer->used, pack);
}

static ZxValue native_pack_buffer(ZxRuntime *r, ZxValue self, const ZxValue *args,
                                  size_t count) {
  (void)self;
  if (count < 2 || args[0].type != ZX_NUMBER || args[0].number <= 0 ||
      args[0].number > 33554448 || args[0].number != floor(args[0].number)) {
    return zx_void();
  }
  char *sha256 = string_argument(r, args, count, 1);
  PackBuffer *buffer = sha256 && sha256_hex(sha256) ? calloc(1, sizeof *buffer) : NULL;
  if (buffer) {
    buffer->size = (size_t)args[0].number;
    memcpy(buffer->sha256, sha256, 65);
    buffer->bytes = malloc(buffer->size);
    if (!buffer->bytes) {
      free(buffer);
      buffer = NULL;
    }
  }
  free(sha256);
  if (!buffer) {
    return zx_void();
  }
  ZxValue state = zx_userdata(r, &buffer_class, buffer, zx_void());
  static const char *const names[] = {"append", "finish", "archive", "close"};
  ZxValue methods[] = {zx_native_closure(r, buffer_append, &state, 1),
                       zx_native_closure(r, buffer_finish, &state, 1),
                       zx_native_closure(r, buffer_archive, &state, 1),
                       zx_native_closure(r, buffer_close, &state, 1)};
  return record(r, names, methods, 4);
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
  zx_register_native(r, "grants.unlockRequest", native_unlock_request);
  zx_register_native(r, "grants.unlockOutcome", native_unlock_outcome);
  zx_register_native(r, "grants.pricesRequest", native_prices_request);
  zx_register_native(r, "grants.packFiles", native_pack_files);
  zx_register_native(r, "grants.packFile", native_pack_file);
  zx_register_native(r, "grants.openPack", native_open_pack);
  zx_register_native(r, "grants.packBuffer", native_pack_buffer);
  zx_register_native(r, "grants.imageMatches", native_image_matches);
  zx_register_native(r, "grants.byteString", native_byte_string);
  zx_register_native(r, "grants.grantReusable", native_grant_reusable);
  zx_register_native(r, "grants.shownPrice", native_shown_price);
  zx_register_native(r, "grants.ownershipRecord", native_ownership_record);
  zx_register_native(r, "grants.parseOwnership", native_parse_ownership);
  zx_register_native(r, "grants.islandStatus", native_island_status);
  zx_register_native(r, "grants.islandGrant", native_island_grant);
  zx_register_native(r, "grants.ownerValid", native_owner_valid);
}
