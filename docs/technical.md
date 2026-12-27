# Grants technical documentation

[Back to the overview](../README.md)

Prices, ownership, download grants and pack checks for Waozi apps. A person
buys a product, such as the Tai Chi course in Practice or Shovey Island, with
Dew. The Waozi node keeps the purchase, charges its own price and hands out a
short-lived grant for downloading the product's packs. A device never
unlocks a product for itself, and a remembered answer never authorizes a
download.

The checks are C (`grants.c`, `grants.h`). `grants.ts` types them for
TypeScript and Lua, `node.ts` makes the node calls, and C code includes
`grants.h`. Lua requires the same entry, `require("waozi/grants/grants")`,
and passes downloaded bytes as Lua byte strings.

## What it checks

| Function | What it does |
| --- | --- |
| `productValid(product)` | A product name: 1 to 47 of `a-z`, `0-9`, `.`, `_`, `-`. |
| `requestBody(product)` | The body naming one product, `{"product":"<name>"}`. |
| `parsePrices(json)` | The node's price list, `{"products":[...]}`. A row counts only with a price above zero, a regular price at least as high and a whole offer end time; other rows are left out. |
| `parseUnlocks(json)` | The products an account owns, `{"unlocks":[{"product"}],"products":[...]}`, with the prices. |
| `parsePurchase(json, product)` | Whether a purchase answer unlocked that product, `{"product":...,"unlocked":true}`. |
| `parseGrant(json, family, now)` | A download grant, `{"grant":"<token>","expires_at":<unix>}`, checked for its product family and still valid at `now`. |
| `parseCatalog(json)` | A pack catalog (schema 1): every pack's practice, language, voice, SHA-256, size and product. One bad row rejects the catalog. |
| `packUrl(base, route, sha256, grant?)` | A pack's address: `https://<host>/<route>/<sha256>.zx`, then `/<grant>` for a paid pack. A loopback node, `http://127.0.0.1:<port>`, is accepted for local development. |
| `packMatches(bytes, size, sha256)` | Whether downloaded bytes (a byte array or a Lua byte string) are exactly the catalog's pack. |
| `byteString(bytes)` | A downloaded byte array as one byte string, each byte one unit, or undefined when an item is not a byte. Lua callers join `ziran/http` chunks with it. |
| `imageMatches(bytes, size, sha256)` | Whether downloaded bytes are exactly a pinned ZX01 image: the size and SHA-256 above and the header the Ziran reader accepts (`ZX01`, revision 1 or 2, its own size, a zero reserved word). |
| `ownerValid(id)` | An account id: 64 lowercase hex characters. |
| `shownPrice(price, now)` | What to show for a product: 100 Dew until the node answers, and the regular price beside the offer while `trialUntil` is after `now` and the regular price is higher. |
| `grantReusable(expiresAt, now)` | Whether a grant may be used again instead of asking the node: it has more than 60 seconds left. |
| `ownershipRecord(accountId, owned)`, `parseOwnership(text, accountId)` | Practice's device-local ownership cache, `{"account_id","taichi"}`. It only shows state offline and never authorizes a download. |
| `islandStatus(json)` | Entity's Dew service status for Shovey Island, `{owner, status, island_owned, connected}`. There is no owner unless it is 64 lowercase hex and the status is neither `signin` nor `unowned`. |
| `islandGrant(json, owner, now)` | A usable Island grant: status `done`, product `shovey.island`, the same owner, an Island token valid at `now` and the `origin` of the node that issued it. |

Grant tokens follow each product family's released client:

- Practice packs (`practiceGrants`): 16 to 510 characters of `0-9`, `A-Z`,
  `a-z`, `_`, `-` and `.`, used as one path segment.
- Shovey Island (`islandGrants`): base64url of at least 88 characters with
  exactly one `.`, expiring at most an hour after `now`.

A grant opens packs only on the node that issued it, so a granted outcome
carries that node's `origin`, and paid packs are downloaded from it.

## Caching

- Read the public price list at most every 600 seconds
  (`pricesRefreshSeconds`).
- Read the owned products once per connected account, then at most every 60
  seconds (`ownedRefreshSeconds`).
- Reuse a grant while it has more than 60 seconds left (`grantReusable`); drop
  one the node refuses. A 403 on a grant means the account no longer owns the
  product: forget the cached ownership.
- The ownership cache only shows state offline. Only the node's answer
  authorizes a download.

## Shovey Island in Lua

Shovey checks Island through these functions. `islandStatus` reads the Dew
service's status, `islandGrant` the grant it reports, `packUrl` addresses the
package at the issuing node (`api/v2/packages/<package id>`) and
`imageMatches` checks the bytes against `packaging/island.json` before they
are cached as `island/<owner>/<sha256>.zx`.

## Where the rules come from

The answers and checks keep the wire format of the released clients: Breeze's
Practice unlocks and downloads (`practice_unlocks.zi`,
`practice_downloads.zi`) and Shovey's Island gate (`island_unlock.zi`,
`island_package.zi`).

## Node calls

`node.ts` makes the account's calls with the Mesh account request
(`ziran/mesh`), so the session, sign-in and one re-login on 401 work
as for every other Mesh call. They are owner-account requests: a guest
without an account id, or a session bound to another account or client
(a delegate), ends `signin` before any request is sent.

| Action | Request | What comes back |
| --- | --- | --- |
| `read` | `GET /api/v1/unlocks` | `owned` (whether the account owns the product) with the prices |
| `balance` | `GET /api/v1/storage/plan` | `balance` with `units` in millionths of Dew after checking the account, asset and scale |
| `buy` | `POST /api/v1/unlocks` `{"product"}` | `unlocked`, or `insufficient` for HTTP 402 |
| `grant` | `POST /api/v1/unlocks/grant` `{"product"}` | `granted` with the grant, its expiry and the node's `origin`, or `refused` for HTTP 403 |

Every action can also end `pending`, `cancelled`, `signin` (the account, its
login or its two-factor step needs attention), `offline` (no answer) or
`failed`.
`startUnlock(options, action, product, family, transport, confirmation?)` starts
one and is polled. For a purchase, pass `{ expectedUnits }` in millionths of
Dew. Repeatable Practice packs also require `expectedStars`, the lifetime
`practice.purchasedStars` from the last account read. Reusing that total
replays the original purchase. A skin bought with purchased stars uses
`{ spendStars }` instead. Read ownership again to reconcile the account after
any purchase. The optional `practice` result includes `ember` ownership and
the amounts deducted for `tidal`, `orbit` and `bloom`. Missing or invalid
star data disables spending. An Ember unlock still appears as `emberOwned: true` in that case. `pricesRequest(origin)` gives the public price list request,
`GET /api/v1/unlocks/products`, for `ziran/http`.

## Packs

A pack is the container the released Waozi apps published their packs in
(revision 30). `pack.c` (`pack.h`) reads only its files, never its program:
the header, the ordered directory, the 128-byte manifest and the sorted file
table are checked, and the program, file and content SHA-256 identities must
match before any file is exposed.

| Function | What it does |
| --- | --- |
| `packFiles(bytes)` | The pack's files with their sizes, or the reason it was refused. |
| `packFile(bytes, name)` | One file's bytes. |
| `openPack(bytes, size, sha256)` | Authenticates the catalog identity and container once; returns an owned archive with `file(name)`, `part(offset, length)` and `close()`. Repeated reads copy only the requested file or byte window (at most 1 MiB). Closed archives return no files; closing twice is safe. Collection also releases the archive. |
| `packBuffer(size, sha256)` | Assembles an HTTP-sized pack in C with `append(bytes)`. `finish()` consumes the buffer and returns bytes only after checking the catalog identity and complete container. `archive()` makes the same checks and returns the opened pack in the buffer's own storage; use it for large packs, which would otherwise become one VM value per byte. `close()` releases an unfinished transfer. |
| `startPackDownload(url, size, sha256)` (`node.ts`) | Downloads a catalog pack with `ziran/http` and keeps it only when it is exactly the catalog's size and SHA-256 and its container checks. The result is the opened archive; `received()` reports the bytes so far. |

## Tests

`tests/grants_rules.c` checks the C rules of `grants.h` as C callers use them, under the sanitizers (its header shows the command). `grants.test.ts` checks every rule above, including the node
outcomes with a fake transport:

    ../../ziran/ziran/tools/private-app ../../ziran/ziran/ziran run grants.test.ts

`tests/private_node.py` starts a waozi/mesh-server build inside its own
network namespace, so nothing but loopback exists, with new keys, dummy
accounts and dummy Dew. It stages Practice's released Tai Chi packs from a
local copy (checked against the catalog) and a ZX01 Island fixture, checks
expired, foreign and current grants on the node, then runs
`node.test.ts`: sign-in, ownership, purchase, insufficient Dew, wrong
owner, expiry, authorized delivery and pack hash mismatches for both
products.

    unshare -rn python3 -I tests/private_node.py --mesh <mesh binary> \
        --practice-packs ~/.local/share/inbe/packages

`tests/pack_check.c` builds packs in memory, checks that every changed byte
the identities cover is refused, and mutates packs under AddressSanitizer and
UndefinedBehaviorSanitizer, as its header shows. A single download holds at
most 32 MiB plus 16 bytes, the limit of `ziran/http` binary transfers.
