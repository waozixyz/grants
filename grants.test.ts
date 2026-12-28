// Unit checks for every contract rule in grants.c: prices, owned products,
// purchases, grants per product family, caching, Practice's ownership
// cache, Shovey Island status and grants, pack addresses and pack checks,
// and the node outcomes. Run from the repository root:
//   ../../ziran/ziran/tools/private-app ../../ziran/ziran/ziran run grants.test.ts
import { print } from "ziran";
import { sha256 } from "ziran/crypto/sha256";
import {
  grantReusable,
  imageMatches,
  islandGrant,
  islandGrants,
  islandStatus,
  ownedRefreshSeconds,
  ownerValid,
  ownershipRecord,
  packMatches,
  byteString,
  packUrl,
  parseCatalog,
  parseGrant,
  parseOwnership,
  parsePrices,
  parsePurchase,
  parseUnlocks,
  practiceGrants,
  pricesRefreshSeconds,
  productValid,
  requestBody,
  shownPrice
} from "./grants";
import { pricesRequest, startUnlock } from "./node";
import type { UnlockOutcome } from "./node";

let failures = 0;
let checks = 0;

function check(ok: boolean, name: string): void {
  checks++;
  if (!ok) {
    failures++;
    print("FAIL " + name);
  }
}

function same(a: unknown, b: unknown, name: string): void {
  check(JSON.stringify(a) === JSON.stringify(b), name + ": " + JSON.stringify(a));
}

const now = 2000000000;
const owner = "0123456789abcdef".repeat(4);
const other = "fedcba9876543210".repeat(4);

// --- Products and request bodies -----------------------------------------
check(productValid("inbe.practice.taichi"), "product name");
check(productValid("shovey.island"), "island product name");
check(!productValid(""), "empty product");
check(!productValid("Inbe.practice"), "upper-case product");
check(!productValid("a".repeat(48)), "product longer than 47");
check(productValid("a".repeat(47)), "product of 47");
check(!productValid("inbe practice"), "space in product");
same(requestBody("inbe.practice.taichi"), '{"product":"inbe.practice.taichi"}', "body");
check(requestBody('x"}') === undefined, "body refuses injection");

// --- Prices ----------------------------------------------------------------
same(
  parsePrices(
    JSON.stringify({
      products: [
        { product: "inbe.practice.taichi", price_units: 50000000, regular_price_units: 100000000, trial_until: now + 10 },
        { product: "zero", price_units: 0, regular_price_units: 1, trial_until: 0 },
        { product: "below", price_units: 10, regular_price_units: 9, trial_until: 0 },
        { product: "fraction", price_units: 1.5, regular_price_units: 2, trial_until: 0 },
        { product: "trial", price_units: 1, regular_price_units: 1, trial_until: 0.5 },
        { product: "missing", price_units: 1, regular_price_units: 1 },
        { product: "Bad", price_units: 1, regular_price_units: 1, trial_until: 0 },
        { product: "equal", price_units: 7, regular_price_units: 7, trial_until: 0 }
      ]
    })
  ),
  [
    { product: "inbe.practice.taichi", priceUnits: 50000000, regularPriceUnits: 100000000, trialUntil: now + 10 },
    { product: "equal", priceUnits: 7, regularPriceUnits: 7, trialUntil: 0 }
  ],
  "price rows: price > 0, regular >= price, integer trial_until"
);
check(parsePrices("{}") === undefined, "prices need products");
check(parsePrices("not json") === undefined, "prices need JSON");
check(pricesRefreshSeconds === 600, "prices refresh at most every 600 s");
check(ownedRefreshSeconds === 60, "owned products refresh at most every 60 s");
const request = pricesRequest("https://api.waozi.xyz");
check(
  request !== undefined &&
    request.method === "GET" &&
    request.url === "https://api.waozi.xyz/api/v1/unlocks/products",
  "public price request"
);
check(pricesRequest("http://example.com") === undefined, "price origin must be https");

// --- Shown price -------------------------------------------------------------
same(shownPrice(undefined, now), { units: 100000000, regularUnits: 100000000 }, "100 Dew before the node answers");
same(
  shownPrice({ product: "p", priceUnits: 50000000, regularPriceUnits: 100000000, trialUntil: now + 1 }, now),
  { units: 50000000, regularUnits: 100000000 },
  "offer shows the regular price"
);
same(
  shownPrice({ product: "p", priceUnits: 50000000, regularPriceUnits: 100000000, trialUntil: now }, now),
  { units: 50000000, regularUnits: 50000000 },
  "ended offer shows one price"
);
same(
  shownPrice({ product: "p", priceUnits: 70000000, regularPriceUnits: 70000000, trialUntil: now + 99 }, now),
  { units: 70000000, regularUnits: 70000000 },
  "offer without a higher regular price shows one price"
);
same(
  shownPrice({ product: "p", priceUnits: 0, regularPriceUnits: 1, trialUntil: 0 }, now),
  { units: 100000000, regularUnits: 100000000 },
  "unusable price shows 100 Dew"
);

// --- Owned products and purchases --------------------------------------------
same(
  parseUnlocks(
    JSON.stringify({
      unlocks: [{ product: "inbe.practice.taichi" }, { product: "BAD" }, {}],
      products: []
    })
  ),
  { owned: ["inbe.practice.taichi"], prices: [] },
  "owned products"
);
check(parseUnlocks('{"unlocks":[]}') === undefined, "owned answer needs products");
check(parseUnlocks('{"products":[]}') === undefined, "owned answer needs unlocks");
check(parsePurchase('{"product":"inbe.practice.taichi","unlocked":true}', "inbe.practice.taichi"), "purchase");
check(!parsePurchase('{"product":"inbe.practice.taichi","unlocked":false}', "inbe.practice.taichi"), "purchase not unlocked");
check(!parsePurchase('{"product":"other","unlocked":true}', "inbe.practice.taichi"), "purchase of another product");
check(!parsePurchase('{"product":"inbe.practice.taichi","unlocked":"true"}', "inbe.practice.taichi"), "purchase flag must be boolean");

// --- Practice grants -----------------------------------------------------------
const practiceToken = "abc_DEF-012.xyz9";
same(
  parseGrant(JSON.stringify({ grant: practiceToken, expires_at: now + 3600 }), practiceGrants, now),
  { grant: practiceToken, expiresAt: now + 3600 },
  "practice grant of 16 chars"
);
check(parseGrant(JSON.stringify({ grant: practiceToken.slice(1), expires_at: now + 60 }), practiceGrants, now) === undefined, "practice grant of 15 chars");
check(parseGrant(JSON.stringify({ grant: "a".repeat(510), expires_at: now + 60 }), practiceGrants, now) !== undefined, "practice grant of 510 chars");
check(parseGrant(JSON.stringify({ grant: "a".repeat(511), expires_at: now + 60 }), practiceGrants, now) === undefined, "practice grant of 511 chars");
check(parseGrant(JSON.stringify({ grant: "abcdefghijklmno/", expires_at: now + 60 }), practiceGrants, now) === undefined, "practice grant with /");
check(parseGrant(JSON.stringify({ grant: "abcdefghijklmno+", expires_at: now + 60 }), practiceGrants, now) === undefined, "practice grant with +");
check(parseGrant(JSON.stringify({ grant: practiceToken, expires_at: now }), practiceGrants, now) === undefined, "expired practice grant");
check(parseGrant(JSON.stringify({ grant: practiceToken, expires_at: now + 0.5 }), practiceGrants, now) === undefined, "fractional expiry");
check(parseGrant(JSON.stringify({ grant: practiceToken }), practiceGrants, now) === undefined, "grant without expiry");
check(parseGrant(JSON.stringify({ grant: practiceToken, expires_at: now + 60 }), 7, now) === undefined, "unknown family");

// --- Island grants ---------------------------------------------------------------
const islandToken = "A".repeat(57) + "." + "b".repeat(30);
check(islandToken.length === 88, "island token fixture is 88 chars");
check(parseGrant(JSON.stringify({ grant: islandToken, expires_at: now + 3600 }), islandGrants, now) !== undefined, "island grant of 88 chars");
check(parseGrant(JSON.stringify({ grant: islandToken.slice(1), expires_at: now + 60 }), islandGrants, now) === undefined, "island grant of 87 chars");
check(parseGrant(JSON.stringify({ grant: islandToken, expires_at: now + 3601 }), islandGrants, now) === undefined, "island grant beyond an hour");
check(parseGrant(JSON.stringify({ grant: islandToken, expires_at: now }), islandGrants, now) === undefined, "expired island grant");
check(parseGrant(JSON.stringify({ grant: "A".repeat(88), expires_at: now + 60 }), islandGrants, now) === undefined, "island grant without a dot");
check(parseGrant(JSON.stringify({ grant: "A".repeat(43) + "." + "b".repeat(43) + ".c", expires_at: now + 60 }), islandGrants, now) === undefined, "island grant with two dots");
check(parseGrant(JSON.stringify({ grant: "." + "b".repeat(88), expires_at: now + 60 }), islandGrants, now) === undefined, "island grant starting with a dot");
check(parseGrant(JSON.stringify({ grant: "b".repeat(88) + ".", expires_at: now + 60 }), islandGrants, now) === undefined, "island grant ending with a dot");
check(parseGrant(JSON.stringify({ grant: "A".repeat(57) + "." + "b".repeat(29) + "=", expires_at: now + 60 }), islandGrants, now) === undefined, "island grant with padding");

function islandAnswer(fields: Record<string, unknown>): string {
  return JSON.stringify({
    status: "done",
    owner,
    product: "shovey.island",
    grant: islandToken,
    expires_at: now + 3600,
    origin: "https://api.waozi.xyz",
    ...fields
  });
}
same(
  islandGrant(islandAnswer({}), owner, now),
  { grant: islandToken, expiresAt: now + 3600, origin: "https://api.waozi.xyz" },
  "usable island grant"
);
same(
  islandGrant(islandAnswer({ origin: "http://127.0.0.1:8080" }), owner, now),
  { grant: islandToken, expiresAt: now + 3600, origin: "http://127.0.0.1:8080" },
  "island grant from a loopback node"
);
check(islandGrant(islandAnswer({ origin: undefined }), owner, now) === undefined, "island grant names its node");
check(islandGrant(islandAnswer({ origin: "http://evil.example" }), owner, now) === undefined, "island grant node must be https");
check(islandGrant(islandAnswer({ owner: other }), owner, now) === undefined, "island grant of another owner");
check(islandGrant(islandAnswer({}), "", now) === undefined, "island grant without an owner");
check(islandGrant(islandAnswer({ owner: owner.toUpperCase() }), owner.toUpperCase(), now) === undefined, "island grant of an upper-case owner");
check(islandGrant(islandAnswer({ status: "pending" }), owner, now) === undefined, "pending island grant");
check(islandGrant(islandAnswer({ status: "unowned" }), owner, now) === undefined, "unowned island grant");
check(islandGrant(islandAnswer({ product: "inbe.practice.taichi" }), owner, now) === undefined, "grant of another product");
check(islandGrant(islandAnswer({ expires_at: now + 3601 }), owner, now) === undefined, "island grant beyond an hour (answer)");
check(islandGrant(islandAnswer({ expires_at: now }), owner, now) === undefined, "expired island grant (answer)");

// --- Island status -------------------------------------------------------------------
same(
  islandStatus(JSON.stringify({ owner, status: "idle", island_owned: true, connected: true })),
  { owner, status: "idle", islandOwned: true, connected: true },
  "island status"
);
same(
  islandStatus(JSON.stringify({ owner, status: "signin", island_owned: true, connected: false })),
  { owner: "", status: "signin", islandOwned: false, connected: false },
  "signin status has no owner"
);
same(
  islandStatus(JSON.stringify({ owner, status: "unowned", island_owned: true, connected: true })),
  { owner: "", status: "unowned", islandOwned: false, connected: true },
  "unowned status has no owner"
);
same(
  islandStatus(JSON.stringify({ owner: owner.slice(1), status: "done", island_owned: true })),
  { owner: "", status: "done", islandOwned: false, connected: false },
  "short owner is no owner"
);
check(islandStatus("[]") === undefined, "status must be an object");
check(ownerValid(owner) && !ownerValid(owner.toUpperCase()) && !ownerValid(owner + "0"), "owner ids");

// --- Grant reuse and Practice's ownership cache -------------------------------
check(grantReusable(now + 61, now), "grant with 61 s left is reused");
check(!grantReusable(now + 60, now), "grant with 60 s left is not reused");
check(!grantReusable(now - 1, now), "expired grant is not reused");
const cache = ownershipRecord(owner, true);
same(cache, '{"account_id":"' + owner + '","taichi":true}', "ownership cache");
check(cache !== undefined && parseOwnership(cache, owner) === true, "cache shows ownership");
check(parseOwnership(ownershipRecord(owner, false) ?? "", owner) === false, "cache shows non-ownership");
check(cache !== undefined && parseOwnership(cache, other) === undefined, "cache of another account");
check(ownershipRecord("x", true) === undefined, "cache needs an account id");
check(parseOwnership('{"account_id":"' + owner + '","taichi":"yes"}', owner) === undefined, "cache flag must be boolean");

// --- Pack catalog and addresses -------------------------------------------------
const hash = sha256("pack");
same(
  parseCatalog(
    JSON.stringify({
      schema: 1,
      packs: [
        { practice: "taichi", language: "", sha256: hash, size: 43819, product: "inbe.practice.taichi" },
        { practice: "taichi", language: "en", voice: "male", sha256: hash, size: 10 }
      ]
    })
  ),
  [
    { practice: "taichi", language: "", voice: "", sha256: hash, size: 43819, product: "inbe.practice.taichi" },
    { practice: "taichi", language: "en", voice: "male", sha256: hash, size: 10, product: "" }
  ],
  "catalog"
);
check(parseCatalog(JSON.stringify({ schema: 2, packs: [] })) === undefined, "catalog schema 1 only");
check(
  parseCatalog(JSON.stringify({ schema: 1, packs: [{ practice: "taichi", language: "", sha256: hash.toUpperCase(), size: 1 }] })) === undefined,
  "one bad catalog row rejects the catalog"
);
same(
  packUrl("https://api.waozi.xyz", "api/v2/packages/inbe.practices", hash),
  "https://api.waozi.xyz/api/v2/packages/inbe.practices/" + hash + ".zx",
  "free pack address"
);
same(
  packUrl("http://127.0.0.1:8080", "api/v2/packages/inbe.practices", hash, practiceToken),
  "http://127.0.0.1:8080/api/v2/packages/inbe.practices/" + hash + ".zx/" + practiceToken,
  "paid pack address on a loopback node"
);
same(
  packUrl("https://api.waozi.xyz", "api/v2/packages/xyz.waozi.shovey-island", hash, islandToken),
  "https://api.waozi.xyz/api/v2/packages/xyz.waozi.shovey-island/" + hash + ".zx/" + islandToken,
  "island pack address"
);
check(packUrl("https://api.waozi.xyz", "api/../x", hash) === undefined, "route without dot segments");
check(packUrl("https://api.waozi.xyz/", "api", hash) === undefined, "origin without a path");
check(packUrl("https://api.waozi.xyz", "api", hash, "short") === undefined, "pack address needs a valid grant");

// --- Pack and image checks: size cap and SHA-256 ----------------------------------
function bytesOf(text: string): number[] {
  const out: number[] = [];
  for (let i = 0; i < text.length; i++) {
    out.push(text.charCodeAt(i));
  }
  return out;
}
const pack = bytesOf("pack");
check(packMatches(pack, 4, hash), "pack matches");
check(!packMatches(pack, 5, hash), "pack size must match");
check(!packMatches(bytesOf("pacK"), 4, hash), "pack hash must match");
check(!packMatches(pack, 4, hash.toUpperCase()), "hash must be lowercase hex");
check(!packMatches([1, 256], 2, hash), "array items must be bytes");

function word(value: number): number[] {
  return [value & 255, (value >> 8) & 255, (value >> 16) & 255, (value >> 24) & 255];
}
function image(revision: number, features: number): number[] {
  const body = bytesOf("island payload");
  return bytesOf("ZX01").concat(word(revision), word(16 + body.length), word(features), body);
}
function hex(bytes: number[]): string {
  let text = "";
  for (let i = 0; i < bytes.length; i++) {
    text += String.fromCharCode(bytes[i]);
  }
  return sha256(text);
}
for (const revision of [1, 2]) {
  const value = image(revision, 0);
  check(imageMatches(value, value.length, hex(value)), "ZX01 revision " + revision);
}
for (const revision of [0, 3, 4]) {
  const value = image(revision, 0);
  check(!imageMatches(value, value.length, hex(value)), "ZX01 revision " + revision + " refused");
}
for (const features of [7, 23, 39, 55]) {
  const value = image(2, features);
  check(imageMatches(value, value.length, hex(value)), "ZX01 features " + features);
}
const reserved = image(1, 1);
check(!imageMatches(reserved, reserved.length, hex(reserved)), "incomplete feature set");
const wrongSize = image(1, 0);
wrongSize[8] = 0;
check(!imageMatches(wrongSize, wrongSize.length, hex(wrongSize)), "header size must be the image size");
const magic = image(1, 0);
magic[3] = 50;
check(!imageMatches(magic, magic.length, hex(magic)), "magic must be ZX01");
const good = image(2, 0);
check(!imageMatches(good, good.length - 1, hex(good)), "image size must match the pin");
check(!imageMatches(good, good.length, hash), "image hash must match the pin");
const joined = byteString(good);
check(joined !== undefined && joined.length === good.length && joined.charCodeAt(4) === good[4],
  "byteString keeps each byte as one unit");
check(joined !== undefined && imageMatches(joined, good.length, hex(good)), "a byte string checks like its bytes");
const high = byteString([0, 128, 255]);
check(high !== undefined && high.length === 3 && high.charCodeAt(2) === 255, "byteString keeps high bytes");
check(byteString([0, 256]) === undefined && byteString([1.5]) === undefined, "byteString refuses non-bytes");

// --- Node outcomes: refusal before any request, one re-login, 402 and 403 ----------
interface Call {
  method: string;
  url: string;
  body: string;
}
function fakeTransport(answers: { status: number; body: string }[]) {
  const calls: Call[] = [];
  return {
    calls,
    transport: {
      start: (request: { method: string; url: string; body: string }) => {
        calls.push({ method: request.method, url: request.url, body: request.body });
        return { state: "started" as const, id: calls.length };
      },
      poll: (id: number) => {
        const answer = answers[id - 1];
        return answer === undefined
          ? { state: "error" as const, error: "no answer" }
          : { state: "done" as const, status: answer.status, body: answer.body, etag: "", headers: [] };
      },
      cancel: (id: number) => ({ state: "cancelled" as const, id })
    }
  };
}

function settle(operation: { poll: () => UnlockOutcome } | undefined): UnlockOutcome | undefined {
  for (let i = 0; operation !== undefined && i < 50; i++) {
    const outcome = operation.poll();
    if (outcome.state !== "pending") {
      return outcome;
    }
  }
  return undefined;
}

function options(accountId: string, bearer: boolean) {
  return {
    origin: "http://127.0.0.1:8080",
    identity: { accountId, publicKey: "", clientId: "grants-check", restore: false },
    session: {
      origin: "http://127.0.0.1:8080",
      accountId,
      clientId: "grants-check",
      value: bearer ? { token: "bearer-token", expiresAt: now + 3600 } : undefined
    },
    sign: () => undefined,
    now: () => now
  };
}

// A guest (no account id) and a delegate (a session bound to another
// account) are refused before any request.
for (const [name, id, session] of [
  ["guest", "", ""],
  ["delegate", owner, other]
]) {
  const fake = fakeTransport([]);
  const value = options(id, true);
  value.session.accountId = session;
  const outcome = settle(startUnlock(value as never, "buy", "inbe.practice.taichi", practiceGrants, fake.transport as never));
  check(outcome !== undefined && outcome.state === "signin" && fake.calls.length === 0, name + " refused before any request: " + JSON.stringify(outcome) + " " + fake.calls.length);
}
check(startUnlock(options(owner, true) as never, "buy", "BAD", practiceGrants, fakeTransport([]).transport as never) === undefined, "invalid product starts nothing");

function bearerCall(status: number, body: string, action: "read" | "buy" | "grant", family = practiceGrants) {
  const fake = fakeTransport([{ status, body }]);
  return {
    fake,
    outcome: settle(startUnlock(options(owner, true) as never, action, action === "grant" && family === islandGrants ? "shovey.island" : "inbe.practice.taichi", family, fake.transport as never))
  };
}
const plan = { account_id: owner, asset_id: "waozi:token", units_per_dew: 1000000, plan: { balance: 1234567 } };
function readBalance(answer: unknown) {
  const fake = fakeTransport([{ status: 200, body: JSON.stringify(answer) }]);
  const result = settle(startUnlock(options(owner, true) as never, "balance", "inbe.practice.taichi", practiceGrants, fake.transport as never));
  check(fake.calls.length === 1 && fake.calls[0].method === "GET" && fake.calls[0].url.endsWith("/api/v1/storage/plan"), "one authenticated balance GET");
  return result;
}
same(readBalance(plan), { state: "balance", units: 1234567 }, "actual Dew millionths");
same(readBalance({ ...plan, plan: { balance: 0 } }), { state: "balance", units: 0 }, "zero Dew");
for (const bad of [{ ...plan, account_id: other }, { ...plan, asset_id: "other" },
  { ...plan, units_per_dew: 1 }, { ...plan, plan: { balance: -1 } }, { ...plan, plan: { balance: 1.5 } }]) {
  same(readBalance(bad), { state: "failed" }, "reject unrelated or invalid balance");
}
const partial = bearerCall(200, '{"unlocks":[{"product":"practice.ember"}],"products":[]}', "read").outcome;
check(partial?.state === "owned" && partial.emberOwned === true && partial.practice === undefined, "Ember independent of star ledger");
const original = fakeTransport([{ status: 200, body: '{"product":"practice.ember","unlocked":true,"price_units":4000000}' }]);
same(settle(startUnlock(options(owner, true) as never, "buy", "practice.ember", practiceGrants, original.transport as never, { expectedUnits: 40000000 })), { state: "unlocked" }, "existing receipt keeps original price");
check(original.calls.length === 1, "no repeat charge for old receipt");
const wallet = bearerCall(200, '{"unlocks":[{"product":"practice.ember"}],"products":[],"purchased_stars":150,"star_spends":{"practice.orbit":80}}', "read").outcome;
check(wallet?.state === "owned" && wallet.practice?.ember === true && wallet.practice.purchasedStars === 150 && wallet.practice.orbit === 80 && wallet.practice.bloom === 0, "account purchases on a shared read");
for (const spends of ['{"practice.tidal":61}', '{"practice.orbit":81}', '{"practice.bloom":1.5}', '{"practice.other":1}']) {
  const malformed = parseUnlocks('{"unlocks":[],"products":[],"purchased_stars":80,"star_spends":' + spends + '}');
  check(malformed !== undefined && malformed.practice === undefined, "reject invalid spend " + spends);
}
const confirmed = fakeTransport([{ status: 200, body: '{"product":"practice.stars.40","unlocked":true}' }]);
const packBuy = startUnlock(options(owner, true) as never, "buy", "practice.stars.40", practiceGrants, confirmed.transport as never, { expectedUnits: 2000000, expectedStars: 0 });
same(settle(packBuy), { state: "unlocked" }, "confirmed pack purchase");
same(settle(packBuy), { state: "unlocked" }, "poll receipt again");
check(confirmed.calls.length === 1 && confirmed.calls[0].body === '{"product":"practice.stars.40","expected_units":2000000,"expected_stars":0}', "one confirmed charge");
check(startUnlock(options(owner, true) as never, "buy", "practice.ember", practiceGrants, confirmed.transport as never, { expectedUnits: -1 }) === undefined, "reject invalid confirmation");
const mixed = fakeTransport([{ status: 409, body: "{}" }]);
same(settle(startUnlock(options(owner, true) as never, "buy", "practice.tidal", practiceGrants, mixed.transport as never, { spendStars: 25 })), { state: "failed" }, "stale star spend");
check(mixed.calls[0].body === '{"product":"practice.tidal","spend_stars":25}', "spend purchased portion");
const insufficient = bearerCall(402, '{"error":"insufficient balance"}', "buy");
same(insufficient.outcome, { state: "insufficient" }, "402 on a purchase is insufficient Dew");
check(insufficient.fake.calls.length === 1 && insufficient.fake.calls[0].method === "POST" && insufficient.fake.calls[0].url === "http://127.0.0.1:8080/api/v1/unlocks", "purchase request");
same(bearerCall(403, '{"error":"product not unlocked"}', "grant").outcome, { state: "refused" }, "403 on a grant is refused");
same(bearerCall(402, "{}", "grant").outcome, { state: "failed" }, "402 on a grant fails");
same(bearerCall(403, "{}", "buy").outcome, { state: "failed" }, "403 on a purchase fails");
same(bearerCall(200, '{"product":"inbe.practice.taichi","unlocked":true}', "buy").outcome, { state: "unlocked" }, "purchase unlocked");
same(
  bearerCall(200, '{"unlocks":[{"product":"inbe.practice.taichi"}],"products":[]}', "read").outcome,
  { state: "owned", owned: true, prices: [] },
  "owned read"
);
same(
  bearerCall(200, JSON.stringify({ grant: practiceToken, expires_at: now + 3600 }), "grant").outcome,
  { state: "granted", grant: practiceToken, expiresAt: now + 3600, origin: "http://127.0.0.1:8080" },
  "grant carries the node that issued it"
);
same(
  bearerCall(200, JSON.stringify({ grant: practiceToken, expires_at: now + 3600 }), "grant", islandGrants).outcome,
  { state: "failed" },
  "a Practice token is not an Island grant"
);
// A 401 with a live bearer token logs in again once: the challenge starts.
const relogin = fakeTransport([{ status: 401, body: "{}" }, { status: 401, body: "{}" }]);
settle(startUnlock(options(owner, true) as never, "read", "inbe.practice.taichi", practiceGrants, relogin.transport as never));
check(relogin.calls.length >= 2 && relogin.calls[1].url.indexOf("/api/v1/sync/challenge?user_id=" + owner) >= 0, "401 logs in again: " + JSON.stringify(relogin.calls));

print(checks + " checks, " + failures + " failed");
if (failures > 0) {
  throw new Error("grants checks failed");
}
