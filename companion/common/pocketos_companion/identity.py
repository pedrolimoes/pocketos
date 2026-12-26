"""The companion's TLS identity."""

from __future__ import annotations

import base64
import datetime as dt
import json
import os
import secrets
import ssl
import tempfile
from dataclasses import dataclass
from pathlib import Path

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import NameOID

from .private_file import restrict, write_private
from .vault import Vault

FILE = "identity.json"
_LABEL = "tls-key"


@dataclass(frozen=True)
class Identity:
    pc_id: str
    cert_der: bytes
    _key_der: bytes

    @property
    def fingerprint(self) -> bytes:
        digest = hashes.Hash(hashes.SHA256())
        digest.update(self.cert_der)
        return digest.finalize()

    def ssl_context(self) -> ssl.SSLContext:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.minimum_version = ssl.TLSVersion.TLSv1_2
        ctx.options |= ssl.OP_NO_COMPRESSION | ssl.OP_NO_RENEGOTIATION
        cert_pem = x509.load_der_x509_certificate(self.cert_der).public_bytes(serialization.Encoding.PEM)
        # The ssl module only loads keys from files, so the file carries the key
        # encrypted under a password that exists only in this process.
        password = secrets.token_hex(32).encode()
        key = serialization.load_der_private_key(self._key_der, None)
        key_pem = key.private_bytes(
            serialization.Encoding.PEM,
            serialization.PrivateFormat.PKCS8,
            serialization.BestAvailableEncryption(password),
        )
        fd, name = tempfile.mkstemp(suffix=".pem")
        try:
            with os.fdopen(fd, "wb") as f:
                restrict(Path(name))
                f.write(cert_pem + key_pem)
            ctx.load_cert_chain(name, password=password)
        finally:
            os.unlink(name)
        return ctx


def create_identity() -> Identity:
    key = ec.generate_private_key(ec.SECP256R1())
    name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "PocketOS Companion")])
    now = dt.datetime.now(dt.UTC)
    cert = (
        x509.CertificateBuilder()
        .subject_name(name)
        .issuer_name(name)
        .public_key(key.public_key())
        .serial_number(x509.random_serial_number())
        .not_valid_before(now - dt.timedelta(days=1))
        .not_valid_after(now + dt.timedelta(days=365 * 20))
        .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
        .sign(key, hashes.SHA256())
    )
    return Identity(
        pc_id=secrets.token_hex(16),
        cert_der=cert.public_bytes(serialization.Encoding.DER),
        _key_der=key.private_bytes(
            serialization.Encoding.DER, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()
        ),
    )


def load_identity(config_dir: Path, vault: Vault) -> Identity:
    path = config_dir / FILE
    if path.exists():
        raw = json.loads(path.read_text("utf-8"))
        return Identity(
            pc_id=raw["pc_id"],
            cert_der=base64.b64decode(raw["cert"]),
            _key_der=vault.open(base64.b64decode(raw["key"]), _LABEL),
        )
    ident = create_identity()
    body = {
        "pc_id": ident.pc_id,
        "cert": base64.b64encode(ident.cert_der).decode(),
        "key": base64.b64encode(vault.seal(ident._key_der, _LABEL)).decode(),
    }
    write_private(path, json.dumps(body, indent=2).encode())
    return ident
