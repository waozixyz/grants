# Changelog

## Unreleased

- Accept current compact Shovey Island images with parent and source line sections.

- Read the signed-in account’s Dew balance and retain Ember ownership independently of star data.
- Support price-confirmed Dew purchases, repeatable star packs and account skin ownership.
- Add `byteString`, which turns a downloaded byte array into one byte string so Lua callers join download chunks without copying byte by byte.
- Read node answers with the `ziran/json` host codec now that the runtime JSON parser is gone, and pin Mesh, HTTP and JSON exactly.
- Give Lua callers the shared checks: Shovey Island's status, grant and ZX01 image checks, with downloaded bytes passed as Lua byte strings.
- Carry the issuing node's origin with every grant, so paid packs download from the node that can open them.
- Add the contract's caching rules: price and ownership refresh intervals, grant reuse while more than 60 seconds remain, Practice's offline ownership cache, and the 100 Dew price shown before the node answers.
- Check every contract rule in `grants.test.ts`, and ownership, purchase, insufficient Dew, expiry, wrong owner and pack hash mismatches against a private Mesh node with `tests/private_node.py`.
- Present Grants in a concise product-first README and preserve API and integration details in linked documentation.
