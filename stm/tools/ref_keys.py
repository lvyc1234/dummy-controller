"""Separate P-256 identity for the STM32 bootloader. No signing key is packaged."""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import re

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec

ROOT = Path(__file__).resolve().parent.parent
HEADER = ROOT / "boot" / "include" / "release_key.h"
PUBLIC = Path(__file__).resolve().with_name("ref_public.pem")


def raw_public(pub: ec.EllipticCurvePublicKey) -> bytes:
    if not isinstance(pub, ec.EllipticCurvePublicKey) or not isinstance(pub.curve, ec.SECP256R1):
        raise ValueError("需要 STM32 专用 P-256 公钥")
    return pub.public_bytes(serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)[1:]


def public() -> ec.EllipticCurvePublicKey:
    pub = serialization.load_pem_public_key(PUBLIC.read_bytes())
    raw = raw_public(pub)
    if HEADER.exists():
        expected = bytes.fromhex("".join(re.findall(r"0x([0-9a-fA-F]{2})", HEADER.read_text("ascii"))))
        if raw != expected:
            raise ValueError("引导公钥与工具公钥不一致")
    return pub


def key_fingerprint(pub: ec.EllipticCurvePublicKey) -> str:
    spki = pub.public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo)
    return hashlib.sha256(spki).hexdigest()


def load_signer(path: Path) -> ec.EllipticCurvePrivateKey:
    import win32crypt
    raw = win32crypt.CryptUnprotectData(path.read_bytes(), None, None, None, 1)[1]
    key = serialization.load_der_private_key(raw, password=None)
    if not isinstance(key, ec.EllipticCurvePrivateKey) or raw_public(key.public_key()) != raw_public(public()):
        raise ValueError("该密钥与主控引导程序不匹配")
    return key


def _publish(pub: ec.EllipticCurvePublicKey) -> None:
    raw = raw_public(pub)
    pem = pub.public_bytes(serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo)
    header = "#pragma once\n#include <stdint.h>\nstatic const uint8_t ref_release_key[64] = {\n"
    for i in range(0, 64, 16):
        header += "    " + ", ".join(f"0x{byte:02x}" for byte in raw[i:i+16]) + ",\n"
    header += "};\n"
    HEADER.parent.mkdir(parents=True, exist_ok=True)
    with HEADER.open("xb") as f:
        f.write(header.encode("ascii"))
    with PUBLIC.open("xb") as f:
        f.write(pem)


def init(path: Path) -> None:
    import win32crypt
    if path.exists() or PUBLIC.exists() or HEADER.exists():
        raise FileExistsError("已存在密钥或公钥，取消初始化。版本迭代请复用原密钥")
    if path.suffix.lower() != ".dpapi" or path.resolve().is_relative_to(ROOT):
        raise ValueError("密钥需要保存在项目外，扩展名 .dpapi")
    key = ec.generate_private_key(ec.SECP256R1())
    raw = key.private_bytes(serialization.Encoding.DER, serialization.PrivateFormat.PKCS8,
                            serialization.NoEncryption())
    sealed = win32crypt.CryptProtectData(raw, "Dummy REF release", None, None, None, 1)
    with path.open("xb") as f:
        f.write(sealed)
    _publish(key.public_key())
    print("STM32 release key SPKI SHA-256", key_fingerprint(load_signer(path).public_key()))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description="首次建立引导信任根，仅限尚未分发引导程序的新工程")
    p.add_argument("key", type=Path, help="工程外的 Windows DPAPI 加密文件，禁止分发")
    p.add_argument("--new-installation", action="store_true", required=True)
    args = p.parse_args()
    init(args.key)
