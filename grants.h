/* Paid content on the Waozi node: which products an account owns, their
   prices, buying one with Dew, and the short-lived grant the node gives
   for downloading a product's packs. The node is the only authority: a
   device never unlocks a product for itself, and a remembered answer
   never authorizes a download.

   This header holds the checks every caller shares: product names, grant
   tokens, the package address of a pack, and the size and SHA-256 a pack
   must match before it is used. */

#ifndef ZIRAN_GRANTS_H
#define ZIRAN_GRANTS_H

#include <stddef.h>

/* Grant tokens differ by product family. Practice packs take a token of
   16 to 510 characters of [0-9A-Za-z_.-]; Shovey Island takes a base64url
   token of at least 88 characters with exactly one '.', valid for at most
   an hour. */
typedef enum { ZX_GRANTS_PRACTICE = 0, ZX_GRANTS_ISLAND = 1 } ZxGrantsFamily;

/* Longest product name, grant token and pack address accepted. */
enum {
  ZX_GRANTS_PRODUCT_MAX = 47,
  ZX_GRANTS_TOKEN_MAX = 510,
  ZX_GRANTS_URL_MAX = 1024
};

/* How long the node's answers are reused, in seconds: the public price
   list at most every 600 s, the owned products at most every 60 s after
   the first read for an account, and a grant while it still has more than
   60 s left. An Island grant is valid for at most an hour. */
enum {
  ZX_GRANTS_PRICES_SECONDS = 600,
  ZX_GRANTS_OWNED_SECONDS = 60,
  ZX_GRANTS_REUSE_MARGIN = 60,
  ZX_GRANTS_ISLAND_LIFETIME = 3600
};

/* What Practice shows before the node answers: 100 Dew in integer
   millionths. */
#define ZX_GRANTS_PRACTICE_SHOWN_UNITS 100000000.0

/* A product name: 1 to 47 of [a-z0-9._-]. */
int zx_grants_product_valid(const char *product, size_t length);

/* An account id: 64 lowercase hex characters. */
int zx_grants_owner_valid(const char *owner, size_t length);

/* A price row the node may answer: a whole price above zero, a whole regular
   price at least as high and a whole offer end time. */
int zx_grants_price_valid(double price_units, double regular_price_units,
                          double trial_until);

/* Whether `token` is a grant of `family` that is still usable at `now`
   (unix seconds) when it expires at `expires_at`. */
int zx_grants_token_valid(ZxGrantsFamily family, const char *token, size_t length,
                          double expires_at, double now);

/* Whether a grant that expires at `expires_at` may be used again at `now`
   instead of asking the node for a new one. */
int zx_grants_grant_reusable(double expires_at, double now);

/* Writes the pack's address on the node: `base` (an https origin, or a loopback
   http://127.0.0.1:<port> node), the package `route`, the pack's lowercase SHA-256 and
   ".zx", then "/" and the grant when one is given. Returns 0 when any part is invalid
   or the address does not fit. */
int zx_grants_pack_url(char *out, size_t capacity, const char *base, const char *route,
                       const char *sha256, const char *grant);

/* Whether the downloaded bytes are exactly the catalog's pack: `size`
   bytes whose SHA-256 is the lowercase hex `sha256`. */
int zx_grants_pack_matches(const unsigned char *bytes, size_t length, size_t size,
                           const char *sha256);

/* Whether the downloaded bytes are exactly a pinned ZX01 image: they match
   `size` and `sha256` as above and start with the ZX01 header the Ziran
   reader accepts (magic "ZX01", revision 1 or 2, the image's own size and
   supported feature flags). Shovey Island is delivered this way. */
int zx_grants_image_matches(const unsigned char *bytes, size_t length, size_t size,
                            const char *sha256);

#endif
