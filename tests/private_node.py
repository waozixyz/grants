#!/usr/bin/env python3
"""Run the node checks against a private Mesh node with dummy accounts and Dew.

The node is a waozi/mesh-server build started inside its own user and
network namespace, where only loopback exists: nothing can reach a live
node. Every key, token and secret is generated for this run, the accounts
are new and Dew comes from the throwaway node's admin credit. Practice's
Tai Chi packs are staged from a local copy and checked against their
catalog hashes; the Island package is a small ZX01 fixture.

    unshare -rn python3 -I tests/private_node.py --mesh ../../mesh-server/mesh \\
        --practice-packs ~/.local/share/inbe/packages

Run from the repository root. `--then COMMAND...` runs an app's end-to-end
check in the same namespace while the node runs, after the checks here.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from cryptography.hazmat.primitives import serialization

ROOT = Path(__file__).resolve().parents[1]
PORT = 18080
ORIGIN = f"http://127.0.0.1:{PORT}"
ADMIN = "grants-private-node-admin"
# Practice's released Tai Chi packs (content/catalog.txt): course, English
# narration and the male narration voice.
TAICHI = {
    "practice-taichi.zx": ("4163ba3bc3b3f383cc7ce6d8d72417bffc376540215397d24d75da5c3fe94453", 43819),
    "practice-taichi.en.zx": ("28e7e49a016fd6350d37db5a591512965aad9b61e751d1173121a6ba36766853", 1952115),
    "practice-taichi.en.male.zx": ("642749156882309768dd974a096607e56afe33e2c4ab2b2ec44845816b73bcda", 2280995),
}
ISLAND_IMAGE = (b"ZX01" + (1).to_bytes(4, "little") + (100).to_bytes(4, "little") + bytes(4)
                + b"grants private node island fixture".ljust(84, b"."))


def raw(key):
    return key.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)


def signing_message(release):
    lines = ["mesh-zib-release-v2"]
    lines += [str(release[name]) for name in ("app_id", "sequence", "version", "runtime", "host_api",
                                              "module_api", "data_schema", "key_id")]
    lines.append(str(len(release["artifacts"])))
    for artifact in release["artifacts"]:
        lines += [artifact["variant"], artifact["sha256"], str(artifact["size"])]
    lines.append(str(len(release["dependencies"])))
    return ("\n".join(lines) + "\n").encode()


def stage(database, store, app, product, packs):
    """Register `app` with a new release key and publish one gated release per
    pack: (sha256, bytes as stored). A pack whose bytes differ from its hash
    is how a corrupted store looks to the node."""
    key = Ed25519PrivateKey.generate()
    with sqlite3.connect(database) as db:
        db.execute("INSERT INTO server_apps(app_id,display_name,status,public_key) VALUES(?,?,'active',?)",
                   (app, app, raw(key).hex()))
        db.execute("INSERT INTO server_app_keys(app_id,key_id,algorithm,public_key) VALUES(?,?,?,?)",
                   (app, "private-node", "ed25519", raw(key).hex()))
    root = store / app
    root.mkdir(parents=True)
    for sequence, (digest, data) in enumerate(packs, 1):
        release = dict(app_id=app, sequence=sequence, version=f"1.0.{sequence}", runtime="kryon-app-v1",
                       host_api=1, module_api=1, data_schema=0, key_id="private-node",
                       artifacts=[dict(variant="module", sha256=digest, size=len(data))], dependencies=[])
        release["signature"] = key.sign(signing_message(release)).hex()
        encoded = json.dumps(release, separators=(",", ":")).encode()
        (root / f"{digest}.zx").write_bytes(data)
        (root / f"{digest}.zx.release-v2.json").write_bytes(encoded)
        (root / f"{digest}.zx.product").write_text(product + "\n")
        (root / "latest-v2.json").write_bytes(encoded)


def grant(issuer, product, expires_at):
    """A pack grant as the node signs it, for the expiry check."""
    import base64
    payload = f"mesh-pack-grant-v1\n{product}\n{expires_at}".encode()
    encode = lambda data: base64.urlsafe_b64encode(data).rstrip(b"=").decode()
    return encode(payload) + "." + encode(issuer.sign(payload))


def status(path):
    try:
        with urllib.request.urlopen(ORIGIN + path, timeout=10) as reply:
            return reply.status
    except urllib.error.HTTPError as error:
        return error.code


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--mesh", type=Path, required=True, help="waozi/mesh-server binary")
    parser.add_argument("--practice-packs", type=Path, required=True,
                        help="folder holding practice-taichi*.zx (checked against the catalog)")
    parser.add_argument("--island", type=Path, help="a ZX01 Island image to serve instead of the fixture")
    parser.add_argument("--ziran", type=Path, default=ROOT.parents[1] / "ziran/ziran/ziran",
                        help="the Ziran compiler that runs node.test.ts")
    parser.add_argument("--then", nargs=argparse.REMAINDER, default=[],
                        help="an app check to run against the node afterwards")
    args = parser.parse_args()
    if subprocess.run(["ip", "route", "get", "1.1.1.1"], capture_output=True).returncode == 0:
        raise SystemExit("run inside a private network namespace: unshare -rn python3 -I tests/private_node.py ...")
    subprocess.run(["ip", "link", "set", "lo", "up"], check=True)

    packs = []
    for name, (digest, size) in TAICHI.items():
        data = (args.practice_packs / name).read_bytes()
        if len(data) != size or hashlib.sha256(data).hexdigest() != digest:
            raise SystemExit(f"{name} is not the catalog's pack")
        packs.append((digest, data))
    # Stored bytes that do not match their hash.
    packs.append(("d" * 64, b"\0" * 64))
    island = args.island.read_bytes() if args.island else ISLAND_IMAGE

    work = Path(tempfile.mkdtemp(prefix="grants-node-", dir=os.environ.get("TMPDIR")))
    node = None
    try:
        issuer = Ed25519PrivateKey.generate()
        seed = issuer.private_bytes(serialization.Encoding.Raw, serialization.PrivateFormat.Raw,
                                    serialization.NoEncryption())
        database = work / "mesh.db"
        environment = dict(PATH="/usr/bin:/bin", HOME=str(work), MESH_ADDR=f"127.0.0.1:{PORT}",
                           MESH_BASE_URL=ORIGIN, MESH_DB=str(database), MESH_LAN_DISCOVERY="0",
                           MESH_NODE_SYNC_INTERVAL_SECONDS="0", MESH_TOKEN_SECRET_HEX=os.urandom(32).hex(),
                           MESH_TOKEN_ISSUER_PRIVATE_KEY_HEX=seed.hex(), MESH_ADMIN_TOKEN=ADMIN)
        log = (work / "node.log").open("wb")
        node = subprocess.Popen([str(args.mesh.resolve())], env=environment, stdout=log, stderr=log, cwd=work)
        for _ in range(100):
            if node.poll() is not None:
                raise SystemExit("the node stopped:\n" + (work / "node.log").read_text()[-2000:])
            try:
                if status("/api/v1/node") == 200:
                    break
            except OSError:
                pass
            time.sleep(0.1)
        else:
            raise SystemExit("the node did not start")
        store = Path(str(database) + ".packages")
        stage(database, store, "inbe.practices", "inbe.practice.taichi", packs)
        stage(database, store, "xyz.waozi.shovey-island", "shovey.island",
              [(hashlib.sha256(island).hexdigest(), island)])

        # Expiry on the node: a correctly signed grant that has expired, or a
        # grant for another product, does not open the course pack.
        course = f"/api/v2/packages/inbe.practices/{TAICHI['practice-taichi.zx'][0]}.zx/"
        now = int(time.time())
        checks = [
            (status(course + grant(issuer, "inbe.practice.taichi", now - 1)), 403, "an expired grant is refused"),
            (status(course + grant(issuer, "shovey.island", now + 600)), 403, "another product's grant is refused"),
            (status(course + grant(Ed25519PrivateKey.generate(), "inbe.practice.taichi", now + 600)), 403,
             "a grant from another issuer is refused"),
            (status(course + grant(issuer, "inbe.practice.taichi", now + 600)), 200, "a current grant opens the pack"),
        ]
        failed = 0
        for got, wanted, name in checks:
            print(("ok   " if got == wanted else "FAIL ") + f"node: {name} ({got})", flush=True)
            failed += got != wanted
        # Never the user's records or account; the node is in this network.
        private = [str(ROOT.parents[1] / "ziran/ziran/tools/private-app"), "--same-network"]
        flow = subprocess.run([*private, str(args.ziran), "run", "node.test.ts"], cwd=ROOT)
        app = subprocess.run([*private, *args.then], cwd=ROOT).returncode if args.then else 0
        if failed or flow.returncode or app:
            raise SystemExit("private node checks failed")
        print("private node: all checks passed", flush=True)
    finally:
        if node is not None and node.poll() is None:
            node.terminate()
            node.wait(timeout=10)
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
