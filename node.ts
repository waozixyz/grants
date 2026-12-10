import { native } from "ziran";
import { startAccountRequest } from "ziran/mesh-module/account-request";
import type {
  AccountRequest,
  AccountRequestOptions,
  AccountRequestResult
} from "ziran/mesh-module/account-request";
import type { Transport } from "ziran/mesh-module/login";
import type { ProductPrice } from "./grants";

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
