import type { Resource } from "ziran";
import { native } from "ziran";

// Paid content on the Waozi node: product names, the node's prices, owned
// products and purchase answers, download grants, pack catalogs, pack
// addresses and the size and SHA-256 a pack must match. The checks live in
// C (grants.c); this entry only types them.

/** Grant token rules: Practice packs (0) or Shovey Island (1). */
export const practiceGrants = 0;
export const islandGrants = 1;

/** Read the public price list at most this often, in seconds. */
export const pricesRefreshSeconds = 600;
/** Read the owned products once per connected account, then at most this often. */
export const ownedRefreshSeconds = 60;

export interface ProductPrice {
  product: string;
  /** Dew in integer millionths the node charges now. */
  priceUnits: number;
  /** The regular price outside an offer. */
  regularPriceUnits: number;
  /** Unix time an offer ends. */
  trialUntil: number;
}

/** Lifetime purchase total and the purchased portion spent on each skin. */
export interface PracticeEntitlements {
  ember: boolean;
  purchasedStars: number;
  tidal: number;
  orbit: number;
  bloom: number;
}

export interface Unlocks {
  practice?: PracticeEntitlements;
  owned: string[];
  prices: ProductPrice[];
}

export interface Grant {
  grant: string;
  /** Unix time the grant stops working. */
  expiresAt: number;
}

export interface CatalogPack {
  practice: string;
  /** Empty for a pack every language shares. */
  language: string;
  /** Empty for the default voice. */
  voice: string;
  sha256: string;
  size: number;
  /** Empty for a free pack. */
  product: string;
}

export const productValid: (product: string) => boolean = native("grants.productValid");
export const requestBody: (product: string) => string | undefined =
  native("grants.requestBody");
export const parsePrices: (json: string) => ProductPrice[] | undefined =
  native("grants.parsePrices");
export const parseUnlocks: (json: string) => Unlocks | undefined =
  native("grants.parseUnlocks");
export const parsePurchase: (json: string, product: string) => boolean =
  native("grants.parsePurchase");
export const parseGrant: (
  json: string,
  family: number,
  now: number
) => Grant | undefined = native("grants.parseGrant");
export const packUrl: (
  base: string,
  route: string,
  sha256: string,
  grant?: string
) => string | undefined = native("grants.packUrl");
/** Whether bytes (a byte array, or a Lua byte string) are exactly the
    catalog's pack. */
export const packMatches: (
  bytes: number[] | string,
  size: number,
  sha256: string
) => boolean = native("grants.packMatches");
export const parseCatalog: (json: string) => CatalogPack[] | undefined =
  native("grants.parseCatalog");

/** An account id: 64 lowercase hex characters. */
export const ownerValid: (owner: string) => boolean = native("grants.ownerValid");

/** Whether a grant may be used again at `now` instead of asking the node:
    it still has more than 60 seconds left. */
export const grantReusable: (expiresAt: number, now: number) => boolean =
  native("grants.grantReusable");

export interface ShownPrice {
  /** What the purchase charges. */
  units: number;
  /** The regular price during an offer; equal to units otherwise. */
  regularUnits: number;
}

/** What to show for a product: 100 Dew until the node answers, and the
    regular price beside the offer while `trialUntil` is after `now` and the
    regular price is higher. */
export const shownPrice: (price: ProductPrice | undefined, now: number) => ShownPrice =
  native("grants.shownPrice");

/** Practice's offline ownership cache for an account,
    {"account_id","taichi"}; undefined for an invalid account id. */
export const ownershipRecord: (accountId: string, owned: boolean) => string | undefined =
  native("grants.ownershipRecord");
/** The cached ownership of `accountId`, or undefined. It only shows state
    while offline and never authorizes a download. */
export const parseOwnership: (text: string, accountId: string) => boolean | undefined =
  native("grants.parseOwnership");

export interface IslandStatus {
  /** "" unless the answer names a valid owner outside "signin"/"unowned". */
  owner: string;
  status: string;
  islandOwned: boolean;
  connected: boolean;
}

/** Entity's Dew service status answer for Shovey Island. */
export const islandStatus: (json: string) => IslandStatus | undefined =
  native("grants.islandStatus");
export interface IslandGrant extends Grant {
  /** The node that issued the grant; only it opens the package. */
  origin: string;
}

/** A usable Island grant for `owner` at `now`, or undefined. */
export const islandGrant: (
  json: string,
  owner: string,
  now: number
) => IslandGrant | undefined = native("grants.islandGrant");
/** Whether bytes (a byte array, or a Lua byte string) are exactly the pinned
    ZX01 image of `size` bytes and SHA-256 `sha256`. */
export const imageMatches: (bytes: number[] | string, size: number, sha256: string) => boolean =
  native("grants.imageMatches");

/** A downloaded byte array as one byte string (each byte one unit), or
    undefined when an item is not a byte. Lua callers join chunks with it. */
export const byteString: (bytes: number[]) => string | undefined = native("grants.byteString");

export interface PackFile {
  name: string;
  size: number;
}

/** The files of a pack whose container and identities check. */
export const packFiles: (
  bytes: number[]
) => { ok: true; files: PackFile[] } | { ok: false; error: string } =
  native("grants.packFiles");
/** One file of a pack, or undefined. */
export const packFile: (bytes: number[], name: string) => number[] | undefined =
  native("grants.packFile");

export interface PackArchive {
  /** One file from the already authenticated container, or undefined. */
  file: (name: string) => number[] | undefined;
  /** A bounded window of the encoded archive, for durable chunk storage. */
  part: (offset: number, length: number) => number[] | undefined;
  /** Release the encoded archive. Safe to call more than once. */
  close: () => void;
}

/** Authenticate and open a catalog pack once for repeated file reads.
    Its owned copy is released by close(), or when the handle is collected. */
export const openPack: (
  bytes: number[] | Resource,
  size: number,
  sha256: string
) => PackArchive | undefined = native("grants.openPack");

export interface PackBuffer {
  /** Append at most 1 MiB; invalid bytes or overflow close the buffer. */
  append: (bytes: number[]) => boolean;
  /** Verify size, catalog SHA-256 and container; consume the buffer. */
  finish: () => number[] | undefined;
  /** The same checks as finish(), then the opened archive. The pack stays in
      the buffer's storage, so use this for anything larger than a few MiB. */
  archive: () => PackArchive | undefined;
  close: () => void;
}

/** Assemble an HTTP-sized catalog pack in C, without per-byte host crossings. */
export const packBuffer: (size: number, sha256: string) => PackBuffer | undefined =
  native("grants.packBuffer");
