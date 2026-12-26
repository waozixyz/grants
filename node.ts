import { native } from "ziran";
import { startAccountRequest } from "ziran/mesh/account-request";
import type {
  AccountRequest,
  AccountRequestOptions,
  AccountRequestResult
} from "ziran/mesh/account-request";
import type { Transport } from "ziran/mesh/login";
import type { PackArchive, PracticeEntitlements, ProductPrice } from "./grants";
import { packBuffer } from "./grants";
import {
  cancel as cancelTransfer,
  pollBytes,
  readBytes,
  startBytes
} from "ziran/http/text";

// The node calls for paid content, made with the account's Mesh session:
// read the owned products, buy one with Dew, or ask for a download grant.
// The requests and the reading of every answer are C (grants.c); this
// entry only joins them to the Mesh account request.

export type UnlockAction = "read" | "balance" | "buy" | "grant";

export type PurchaseConfirmation =
  | { expectedUnits: number; expectedStars?: number }
  | { spendStars: number };

export type UnlockOutcome =
  | { state: "pending" | "cancelled" | "signin" | "offline" | "failed" }
  | { state: "insufficient" | "refused" | "unlocked" }
  | { state: "balance"; units: number }
  | { state: "owned"; owned: boolean; prices: ProductPrice[]; practice?: PracticeEntitlements; emberOwned?: boolean }
  | { state: "granted"; grant: string; expiresAt: number; origin: string };

export interface UnlockOperation {
  poll: () => UnlockOutcome;
  cancel: () => UnlockOutcome;
}

const unlockRequest: (
  action: UnlockAction,
  product: string,
  confirmation?: PurchaseConfirmation
) => AccountRequest | undefined = native("grants.unlockRequest");
const unlockOutcome: (
  action: UnlockAction,
  product: string,
  result: AccountRequestResult,
  family: number,
  now: number
) => UnlockOutcome = native("grants.unlockOutcome");

/** The public price list request for ziran/http, at a node origin such as
    https://api.waozi.xyz. */
export const pricesRequest: (origin: string) =>
  | {
      method: "GET";
      url: string;
      headers: { name: string; value: string }[];
      body: string;
      timeout: number;
      maxBytes: number;
    }
  | undefined = native("grants.pricesRequest");

/** Starts one unlock call for `product`; undefined for an invalid product.
    `family` chooses the grant token rules (practiceGrants, islandGrants). */
export function startUnlock(
  options: AccountRequestOptions,
  action: UnlockAction,
  product: string,
  family: number,
  transport: Transport,
  confirmation?: PurchaseConfirmation
): UnlockOperation | undefined {
  const request = unlockRequest(action, product, confirmation);
  if (request === undefined) {
    return undefined;
  }
  const operation = startAccountRequest(options, request, transport);
  // A grant only opens packs on the node that issued it.
  function settle(result: AccountRequestResult): UnlockOutcome {
    const outcome = unlockOutcome(action, product, result, family, options.now());
    return outcome.state === "granted" ? { ...outcome, origin: options.origin } : outcome;
  }
  return {
    poll: () => settle(operation.poll()),
    cancel: () => settle(operation.cancel())
  };
}

export type PackDownload =
  | { state: "pending" }
  | { state: "done"; archive: PackArchive }
  | { state: "failed"; reason: string };

export interface PackDownloadOperation {
  poll: () => PackDownload;
  /** Bytes received so far, for progress against the catalog size. */
  received: () => number;
  cancel: () => void;
}

/** Downloads one catalog pack from its address (see packUrl): the bytes
    count only when they are exactly the catalog's size and SHA-256 and
    the container and its identities check. The result is the opened
    archive; close it when its files and parts have been read. */
export function startPackDownload(
  url: string,
  size: number,
  sha256: string
): PackDownloadOperation {
  const buffer = packBuffer(size, sha256);
  const started = startBytes({ url, headers: [], timeout: 120000, maxBytes: size });
  let id = started.state === "started" ? started.id : -1;
  let result: PackDownload =
    started.state === "started" && buffer !== undefined
      ? { state: "pending" }
      : {
          state: "failed",
          reason: started.state === "error" ? started.error : started.state
        };
  if (result.state === "failed") {
    buffer?.close();
    if (id >= 0) {
      cancelTransfer(id);
    }
  }
  let reading = false;
  let received = 0;
  function finish(): PackDownload {
    const archive = buffer?.archive();
    return archive !== undefined
      ? { state: "done", archive }
      : { state: "failed", reason: "pack does not match or open" };
  }
  return {
    poll: () => {
      if (result.state !== "pending") {
        return result;
      }
      const step = reading ? readBytes(id) : pollBytes(id);
      if (step.state === "pending") {
        return result;
      }
      if (step.state === "bytes") {
        if (step.status !== 200) {
          result = { state: "failed", reason: "HTTP " + step.status };
          cancelTransfer(id);
          buffer?.close();
          return result;
        }
        reading = true;
        return result;
      }
      if (step.state === "chunk") {
        if (buffer === undefined || !buffer.append(step.bytes)) {
          result = { state: "failed", reason: "invalid pack chunk" };
          cancelTransfer(id);
          buffer?.close();
          return result;
        }
        received += step.bytes.length;
        if (step.last) {
          result = finish();
        }
        return result;
      }
      result = {
        state: "failed",
        reason: step.state === "error" ? step.error : step.state
      };
      buffer?.close();
      return result;
    },
    received: () => received,
    cancel: () => {
      if (result.state === "pending" && id >= 0) {
        cancelTransfer(id);
        buffer?.close();
        result = { state: "failed", reason: "cancelled" };
      }
    }
  };
}
