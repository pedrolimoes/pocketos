"""Regenerate handshake.json. Standard library only, on purpose: the vectors must
not depend on the companion's own implementation.

    python protocol/vectors/generate.py
"""

import base64
import hashlib
import hmac
import json
from pathlib import Path


def seq(start: int, n: int = 32) -> bytes:
    return bytes((start + i) & 0xFF for i in range(n))


def value(data: bytes) -> dict[str, str]:
    return {"hex": data.hex(), "b64": base64.b64encode(data).decode()}


def auth(name, secret, device_id, snonce, cnonce, fp):
    client = b"pocketos-auth-v1 client" + device_id.encode() + snonce + cnonce + fp
    server = b"pocketos-auth-v1 server" + device_id.encode() + cnonce + snonce + fp
    return {
        "name": name,
        "device_id": device_id,
        "secret": value(secret),
        "snonce": value(snonce),
        "cnonce": value(cnonce),
        "fp": value(fp),
        "client_message_hex": client.hex(),
        "client_mac": value(hmac.digest(secret, client, "sha256")),
        "server_message_hex": server.hex(),
        "server_mac": value(hmac.digest(secret, server, "sha256")),
    }


def pairing(name, device_id, nd, ns, fp):
    commit = b"pocketos-pair-v1" + nd + device_id.encode() + fp
    sas = b"pocketos-sas-v1" + fp + nd + ns + device_id.encode()
    digest = hashlib.sha256(sas).digest()
    return {
        "name": name,
        "device_id": device_id,
        "nd": value(nd),
        "ns": value(ns),
        "fp": value(fp),
        "commit_message_hex": commit.hex(),
        "commit": value(hashlib.sha256(commit).digest()),
        "sas_message_hex": sas.hex(),
        "sas_sha256_hex": digest.hex(),
        "code": f"{int.from_bytes(digest[:4], 'big') % 1_000_000:06d}",
    }


def nonce_for(prefix: str, device_id: str, nd: bytes, fp: bytes) -> bytes:
    """First counter nonce whose code starts with `prefix`, to cover zero padding."""
    i = 0
    while True:
        ns = hashlib.sha256(b"vector" + i.to_bytes(4, "big")).digest()
        if pairing("", device_id, nd, ns, fp)["code"].startswith(prefix):
            return ns
        i += 1


def main() -> None:
    dev_a = "00112233445566778899aabbccddeeff"
    dev_b = "deadbeef" * 4
    fp_a = hashlib.sha256(b"PocketOS test certificate A").digest()
    fp_b = hashlib.sha256(b"PocketOS test certificate B").digest()
    nd, ns = seq(0x40), seq(0x80)
    doc = {
        "description": "Test vectors for protocol/PROTOCOL.md section 3. device_id enters every "
        "message as its 32 ASCII characters, not as 16 decoded bytes. The code is a "
        "zero-padded six-digit string.",
        "version": 1,
        "auth": [
            auth("basic", seq(0x00), dev_a, seq(0x20), seq(0x60), fp_a),
            auth("all ones secret, high bytes", b"\xff" * 32, dev_b, seq(0xF0), seq(0xC8), fp_b),
        ],
        "pairing": [
            pairing("basic", dev_a, nd, ns, fp_a),
            pairing("same nonces, other certificate (man in the middle)", dev_a, nd, ns, fp_b),
            pairing("other device", dev_b, nd, ns, fp_a),
            pairing("leading zeros", dev_a, nd, nonce_for("00", dev_a, nd, fp_a), fp_a),
        ],
    }
    out = Path(__file__).with_name("handshake.json")
    out.write_text(json.dumps(doc, indent=2) + "\n", encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
