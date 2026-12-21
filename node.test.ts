// The node calls against a private Mesh node with dummy accounts and dummy
// Dew only. tests/private_node.py starts the node inside its own network
// namespace (nothing but loopback exists), stages the packs and runs this
// file; it never reaches a live node. Accounts sign in exactly as the apps
// do: new ML-DSA keys, the Mesh challenge and login, then bearer requests.
import { print } from "ziran";
import { sha256 } from "ziran/crypto/sha256";
import { accountSigner, createKeys } from "ziran/mesh/keys";
import type { AccountKeys } from "ziran/mesh/keys";
import { generate, publicKey, sign, verify } from "ziran/mldsa44/keys";
import { cancel, poll, pollBytes, readBytes, start, startBytes } from "ziran/http/text";
import { now } from "ziran/time/time";
import {
  grantReusable,
  imageMatches,
  islandGrant,
  islandGrants,
  packUrl,
  parseGrant,
  parsePrices,
  practiceGrants
} from "./grants";
import { startPackDownload, startUnlock } from "./node";
import type { PackDownload, PackDownloadOperation, UnlockAction, UnlockOutcome } from "./node";

const origin = "http://127.0.0.1:18080";
// The throwaway node's admin token; private_node.py starts it with this one.
const admin = "grants-private-node-admin";
const taichi = "inbe.practice.taichi";
const island = "shovey.island";
const practiceRoute = "api/v2/packages/inbe.practices";
const islandRoute = "api/v2/packages/xyz.waozi.shovey-island";
// The released Tai Chi packs of Practice's catalog: course, narration and
// the male narration voice.
const course = { sha256: "4163ba3bc3b3f383cc7ce6d8d72417bffc376540215397d24d75da5c3fe94453", size: 43819 };
const narration = { sha256: "28e7e49a016fd6350d37db5a591512965aad9b61e751d1173121a6ba36766853", size: 1952115 };
const male = { sha256: "642749156882309768dd974a096607e56afe33e2c4ab2b2ec44845816b73bcda", size: 2280995 };
// private_node.py stages this ZX01 image as the Island package: the
// 16-byte header (magic, revision 1, size 100, reserved 0) and 84 bytes.
const islandImage =
  "ZX01\u0001\u0000\u0000\u0000\u0064\u0000\u0000\u0000\u0000\u0000\u0000\u0000" +
  "grants private node island fixture".padEnd(84, ".");
const islandPack = { sha256: sha256(islandImage), size: 100 };

let failures = 0;
let checks = 0;

function check(ok: boolean, name: string): void {
  checks++;
  print((ok ? "ok   " : "FAIL ") + name);
  if (!ok) {
    failures++;
  }
}

const transport = { start, poll, cancel };
const provider = { generate, publicKey, sign, verify };

interface Account {
  name: string;
  keys: AccountKeys;
  session: {
    origin: string;
    accountId: string;
    clientId: string;
    value: {
      token: string;
      alias: string;
      aliasKnown: boolean;
      picture: number;
      pictureKnown: boolean;
      expiresIn: number;
      serverTime: number;
      loginTime: number;
      expiresAt: number;
    };
  };
}

function account(name: string): Account {
  const created = createKeys(provider);
  if (!created.ok) {
    throw new Error("cannot create keys for " + name);
  }
  return {
    name,
    keys: created.keys,
    session: {
      origin,
      accountId: created.keys.accountId,
      clientId: "grants-" + name,
      value: {
        token: "",
        alias: "",
        aliasKnown: false,
        picture: 0,
        pictureKnown: false,
        expiresIn: 0,
        serverTime: 0,
        loginTime: 0,
        expiresAt: 0
      }
    }
  };
}

function settle<T extends { state: string }>(poll: () => T): T {
  const deadline = now() + 60;
  let result = poll();
  while (result.state === "pending" && now() < deadline) {
    result = poll();
  }
  return result;
}

function unlock(who: Account, action: UnlockAction, product: string, family: number): UnlockOutcome {
  const operation = startUnlock(
    {
      origin,
      identity: {
        accountId: who.keys.accountId,
        publicKey: who.keys.publicKey,
        clientId: who.session.clientId,
        restore: false
      },
      session: who.session,
      sign: accountSigner(who.keys, provider),
      now
    },
    action,
    product,
    family,
    transport
  );
  if (operation === undefined) {
    return { state: "failed" };
  }
  return settle(operation.poll);
}

function request(method: "GET" | "POST", path: string, body: string, headers: { name: string; value: string }[]): { status: number; body: string } {
  const started = start({ method, url: origin + path, headers, body, timeout: 15000, maxBytes: 65536 });
  if (started.state !== "started") {
    return { status: 0, body: "" };
  }
  const id = started.id;
  const result = settle(() => poll(id));
  return result.state === "done" ? { status: result.status, body: result.body } : { status: 0, body: "" };
}

// One request with the account's bearer session, as Entity's Dew service
// sends the Island purchase at its quoted price.
function bearer(who: Account, method: "GET" | "POST", path: string, body: string) {
  return request(method, path, body, [
    { name: "X-Mesh-User", value: who.keys.accountId },
    { name: "X-Mesh-Client", value: who.session.clientId },
    { name: "Authorization", value: "Bearer " + who.session.value.token },
    { name: "Content-Type", value: "application/json" }
  ]);
}

function bytesAt(url: string | undefined, limit: number): number[] | undefined {
  if (url === undefined) {
    return undefined;
  }
  const started = startBytes({ url, headers: [], timeout: 15000, maxBytes: limit });
  if (started.state !== "started") {
    return undefined;
  }
  const id = started.id;
  const head = settle(() => pollBytes(id));
  if (head.state !== "bytes" || head.status !== 200) {
    cancel(id);
    return undefined;
  }
  const bytes: number[] = [];
  for (;;) {
    const chunk = settle(() => readBytes(id));
    if (chunk.state !== "chunk") {
      return undefined;
    }
    for (let i = 0; i < chunk.bytes.length; i++) {
      bytes.push(chunk.bytes[i]);
    }
    if (chunk.last) {
      return bytes;
    }
  }
}

function credit(who: Account, units: number): boolean {
  const answer = request(
    "POST",
    "/api/v1/admin/tokens/manual-credit",
    JSON.stringify({ account_id: who.keys.accountId, app_id: "inbe", amount: units, source_ref: "grants-private-node-" + who.name }),
    [
      { name: "X-Mesh-Admin", value: admin },
      { name: "Content-Type", value: "application/json" }
    ]
  );
  return answer.status === 200;
}

function download(url: string | undefined, pack: { sha256: string; size: number }): PackDownload {
  if (url === undefined) {
    return { state: "failed", reason: "no address" };
  }
  const operation: PackDownloadOperation = startPackDownload(url, pack.size, pack.sha256);
  return settle(operation.poll);
}

function opened(result: PackDownload): boolean {
  if (result.state !== "done") {
    return false;
  }
  const window = result.archive.part(0, 16);
  result.archive.close();
  return window !== undefined && window.length === 16;
}

// --- Accounts: alice buys, bob has too little Dew, carol owns nothing -------
const alice = account("alice");
const bob = account("bob");
const carol = account("carol");

// Ownership before buying: the first read signs in (registering the account)
// and the node answers with its prices.
const first = unlock(alice, "read", taichi, practiceGrants);
check(first.state === "owned" && !first.owned, "alice owns nothing yet: " + JSON.stringify(first));
check(
  first.state === "owned" &&
    first.prices.some((price) => price.product === taichi && price.priceUnits === 100000000),
  "the node prices Tai Chi at 100 Dew"
);
check(alice.session.value.token !== "", "alice signed in with a bearer token");
check(unlock(bob, "read", taichi, practiceGrants).state === "owned", "bob signs in");
check(unlock(carol, "read", taichi, practiceGrants).state === "owned", "carol signs in");
check(credit(alice, 200000000), "dummy Dew: alice gets 200");
check(credit(bob, 10000000), "dummy Dew: bob gets 10");

// Insufficient funds: 402 is insufficient, and nothing is owned afterwards.
const short = unlock(bob, "buy", taichi, practiceGrants);
check(short.state === "insufficient", "bob cannot afford Tai Chi: " + JSON.stringify(short));
const afterShort = unlock(bob, "read", taichi, practiceGrants);
check(afterShort.state === "owned" && !afterShort.owned, "bob still owns nothing");

// Wrong owner: an account that does not own the product gets no grant.
check(unlock(carol, "grant", taichi, practiceGrants).state === "refused", "carol is refused a Tai Chi grant (403)");

// Purchase and ownership.
const bought = unlock(alice, "buy", taichi, practiceGrants);
check(bought.state === "unlocked", "alice buys Tai Chi: " + JSON.stringify(bought));
const owned = unlock(alice, "read", taichi, practiceGrants);
check(owned.state === "owned" && owned.owned, "alice owns Tai Chi");
check(unlock(bob, "grant", taichi, practiceGrants).state === "refused", "bob is still refused after alice buys");

// Grant and authorized delivery of the real course and narration packs.
const granted = unlock(alice, "grant", taichi, practiceGrants);
check(granted.state === "granted" && granted.origin === origin, "alice gets a grant from this node: " + JSON.stringify(granted));
if (granted.state === "granted") {
  const token = granted.grant;
  check(grantReusable(granted.expiresAt, now()), "a fresh grant is reused");
  check(!grantReusable(granted.expiresAt, granted.expiresAt - 60), "a grant with a minute left is not reused");
  // Expiry: the same answer read after its expiry is not a grant.
  check(
    parseGrant(JSON.stringify({ grant: token, expires_at: granted.expiresAt }), practiceGrants, granted.expiresAt) === undefined,
    "the grant expires"
  );
  check(opened(download(packUrl(granted.origin, practiceRoute, course.sha256, token), course)), "the course pack (43,819 bytes) downloads, checks and opens");
  check(download(packUrl(granted.origin, practiceRoute, narration.sha256, token), narration).state === "done", "English narration downloads and checks");
  check(download(packUrl(granted.origin, practiceRoute, male.sha256, token), male).state === "done", "male narration downloads and checks");
  // Without a grant, or with one for another product, the node refuses.
  const bare = download(packUrl(origin, practiceRoute, course.sha256), course);
  check(bare.state === "failed" && bare.reason === "HTTP 403", "a paid pack without a grant is refused: " + JSON.stringify(bare));
  // Pack hash mismatch: real bytes from the node that are not the expected pack.
  const swapped = download(packUrl(origin, practiceRoute, narration.sha256, token), { sha256: male.sha256, size: narration.size });
  check(swapped.state === "failed", "bytes that do not match the expected SHA-256 are refused");
  const capped = download(packUrl(origin, practiceRoute, narration.sha256, token), { sha256: narration.sha256, size: narration.size - 1 });
  check(capped.state === "failed", "a pack larger than its catalog size is refused");
  const tampered = download(packUrl(origin, practiceRoute, "d".repeat(64), token), { sha256: "d".repeat(64), size: 64 });
  check(tampered.state === "failed" && tampered.reason === "HTTP 503", "the node refuses stored bytes that do not match their hash: " + JSON.stringify(tampered));
}

// --- Shovey Island: quoted purchase, grant, wrong owner, ZX01 delivery ------
check(unlock(carol, "grant", island, islandGrants).state === "refused", "carol is refused an Island grant (403)");
const prices = request("GET", "/api/v1/unlocks/products", "", []);
const rows = parsePrices(prices.body);
let units = 0;
for (let i = 0; rows !== undefined && i < rows.length; i++) {
  if (rows[i].product === island) {
    units = rows[i].priceUnits;
  }
}
check(units === 85000000, "the node quotes Island at 85 Dew");
check(bearer(alice, "POST", "/api/v1/unlocks", JSON.stringify({ product: island })).status === 409, "Island needs the quoted price (409)");
check(bearer(bob, "POST", "/api/v1/unlocks", JSON.stringify({ product: island, expected_units: units })).status === 402, "bob cannot afford Island (402)");
check(bearer(alice, "POST", "/api/v1/unlocks", JSON.stringify({ product: island, expected_units: units })).status === 200, "alice buys Island at the quoted price");
const islandRead = unlock(alice, "read", island, islandGrants);
check(islandRead.state === "owned" && islandRead.owned, "alice owns Island");
check(unlock(bob, "grant", island, islandGrants).state === "refused", "bob is refused an Island grant");
const islandToken = unlock(alice, "grant", island, islandGrants);
check(islandToken.state === "granted", "alice gets an Island grant: " + JSON.stringify(islandToken));
if (islandToken.state === "granted") {
  // What Entity's Dew service reports to Shovey for this grant.
  const answer = JSON.stringify({
    status: "done",
    owner: alice.keys.accountId,
    product: island,
    grant: islandToken.grant,
    expires_at: islandToken.expiresAt,
    origin: islandToken.origin
  });
  const usable = islandGrant(answer, alice.keys.accountId, now());
  check(usable !== undefined && usable.origin === origin, "the node's Island grant is usable for alice");
  check(islandGrant(answer, bob.keys.accountId, now()) === undefined, "the grant is not usable for another owner");
  check(islandGrant(answer, alice.keys.accountId, islandToken.expiresAt) === undefined, "the Island grant expires");
  if (usable !== undefined) {
    const bytes = bytesAt(packUrl(usable.origin, islandRoute, islandPack.sha256, usable.grant), islandPack.size + 1);
    check(bytes !== undefined && imageMatches(bytes, islandPack.size, islandPack.sha256), "the Island image downloads and matches its pin");
    check(bytes !== undefined && !imageMatches(bytes, islandPack.size, course.sha256), "the Island image does not match another hash");
    check(bytesAt(packUrl(origin, islandRoute, islandPack.sha256), islandPack.size + 1) === undefined, "the Island image needs a grant");
  }
  // A Practice grant does not open Island, nor an Island grant Practice.
  if (granted.state === "granted") {
    check(bytesAt(packUrl(origin, islandRoute, islandPack.sha256, granted.grant), islandPack.size + 1) === undefined, "a Tai Chi grant does not open Island");
    check(download(packUrl(origin, practiceRoute, course.sha256, islandToken.grant), course).state === "failed", "an Island grant does not open Tai Chi");
  }
}

print(checks + " checks, " + failures + " failed");
if (failures > 0) {
  throw new Error("private node checks failed");
}
