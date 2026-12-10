import { native } from "ziran";

// Paid content on the Waozi node: product names, the node's prices, owned
// products and purchase answers, download grants, pack catalogs, pack
// addresses and the size and SHA-256 a pack must match. The checks live in
// C (grants.c); this entry only types them.

/** Grant token rules: Practice packs (0) or Shovey Island (1). */
export const practiceGrants = 0;
export const islandGrants = 1;

export interface ProductPrice {
  product: string;
  /** Dew in integer millionths the node charges now. */
  priceUnits: number;
  /** The regular price outside an offer. */
  regularPriceUnits: number;
  /** Unix time an offer ends. */
  trialUntil: number;
}

export interface Unlocks {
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
export const packMatches: (bytes: number[], size: number, sha256: string) => boolean =
  native("grants.packMatches");
export const parseCatalog: (json: string) => CatalogPack[] | undefined =
  native("grants.parseCatalog");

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
