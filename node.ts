import { native } from "ziran";
import { startAccountRequest } from "ziran/mesh-module/account-request";
import type {
  AccountRequest,
  AccountRequestOptions,
  AccountRequestResult
} from "ziran/mesh-module/account-request";
import type { Transport } from "ziran/mesh-module/login";
import type { ProductPrice } from "./grants";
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

export type UnlockAction = "read" | "buy" | "grant";

export type UnlockOutcome =
  | { state: "pending" | "cancelled" | "signin" | "offline" | "failed" }
  | { state: "insufficient" | "refused" | "unlocked" }
  | { state: "owned"; owned: boolean; prices: ProductPrice[] }
  | { state: "granted"; grant: string; expiresAt: number };

export interface UnlockOperation {
  poll: () => UnlockOutcome;
  cancel: () => UnlockOutcome;
}

const unlockRequest: (
  action: UnlockAction,
  product: string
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
  transport: Transport
): UnlockOperation | undefined {
  const request = unlockRequest(action, product);
  if (request === undefined) {
    return undefined;
  }
  const operation = startAccountRequest(options, request, transport);
  return {
    poll: () => unlockOutcome(action, product, operation.poll(), family, options.now()),
    cancel: () =>
      unlockOutcome(action, product, operation.cancel(), family, options.now())
  };
}

export type PackDownload =
  | { state: "pending" }
  | { state: "done"; bytes: number[] }
  | { state: "failed"; reason: string };

export interface PackDownloadOperation {
  poll: () => PackDownload;
  cancel: () => void;
}

const packMatches: (bytes: number[], size: number, sha256: string) => boolean =
  native("grants.packMatches");
const packFiles: (bytes: number[]) => { ok: boolean; error?: string } =
  native("grants.packFiles");

/** Downloads one catalog pack from its address (see packUrl): the bytes
    count only when they are exactly the catalog's size and SHA-256 and
    the container and its identities check. */
export function startPackDownload(
  url: string,
  size: number,
  sha256: string
): PackDownloadOperation {
  const started = startBytes({ url, headers: [], timeout: 120000, maxBytes: size });
  let id = started.state === "started" ? started.id : -1;
  let result: PackDownload =
    started.state === "started"
      ? { state: "pending" }
      : {
          state: "failed",
          reason: started.state === "error" ? started.error : started.state
        };
  const bytes: number[] = [];
  let reading = false;
  function finish(): PackDownload {
    if (!packMatches(bytes, size, sha256)) {
      return { state: "failed", reason: "pack does not match the catalog" };
    }
    const files = packFiles(bytes);
    return files.ok
      ? { state: "done", bytes }
      : { state: "failed", reason: files.error ?? "pack does not open" };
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
          return result;
        }
        reading = true;
        return result;
      }
      if (step.state === "chunk") {
        for (let index = 0; index < step.bytes.length; index++) {
          bytes.push(step.bytes[index]);
        }
        if (step.last) {
          result = finish();
        }
        return result;
      }
      result = {
        state: "failed",
        reason: step.state === "error" ? step.error : step.state
      };
      return result;
    },
    cancel: () => {
      if (result.state === "pending" && id >= 0) {
        cancelTransfer(id);
        result = { state: "failed", reason: "cancelled" };
      }
    }
  };
}
