"""Create, inspect and authenticate dual-slot Dummy REF and initial SWD images."""
from __future__ import annotations

import argparse
from dataclasses import dataclass
from hashlib import sha256
from pathlib import Path
import re
import struct
import sys
import zlib

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import ec, utils

from ref_keys import key_fingerprint, load_signer, public, raw_public

FLASH_BASE = 0x08000000
SLOTS = {"A": 0x08020000, "B": 0x08080000}
SLOT_LEN = 0x60000
IMAGE_MIN, IMAGE_MAX = 4096, SLOT_LEN - 512
MAGIC = b"DMYREF01"
BOARD = b"DUMMY-F405RG"
SIGNED = struct.Struct("<8s16s16sIIII32s8s")
HEADER_LEN = SIGNED.size + 64
PACKAGE_MAX = 2 * (HEADER_LEN + IMAGE_MAX)
PUBLIC_ALGORITHM = ec.ECDSA(hashes.SHA256())
VERSION_PATTERN = re.compile(r"(?:0|[1-9][0-9]{0,2})(?:\.(?:0|[1-9][0-9]{0,2})){2}")
BOOT_MAX = 0xC000
FACTORY_LEN = SLOTS["B"] - FLASH_BASE
APP_MARKER = re.compile(rb"DMYREF01:([0-9.]{5,11})\x00")


def require(condition, message: str) -> None:
    if not condition:
        raise ValueError(message)


def version_code(version: str) -> int:
    require(VERSION_PATTERN.fullmatch(version), "版本号应为 x.y.z，每段 0 至 999，不能加前导零")
    a, b, c = map(int, version.split("."))
    return a * 1000000 + b * 1000 + c


def _check_vectors(image: bytes, base: int) -> None:
    sp, reset = struct.unpack_from("<II", image)
    require(0x20000000 < sp <= 0x20020000 and sp % 8 == 0, "初始栈指针错误")
    require(reset & 1 and base + 0x188 <= (reset & ~1) < base + len(image),
            f"复位向量错误，请核对镜像链接地址 0x{base:08X}")


def _manifest(image: bytes, slot: str, version: str) -> bytes:
    number = version_code(version)
    require(number > 0, "0.0.0 保留给恢复模式")
    require(IMAGE_MIN <= len(image) <= IMAGE_MAX, f"{slot} 槽镜像超出尺寸限制")
    _check_vectors(image, SLOTS[slot])
    require(set(APP_MARKER.findall(image)) == {version.encode("ascii")},
            f"{slot} 槽应用内没有匹配的 DMYREF01 版本标记，或混入其他版本")
    return SIGNED.pack(MAGIC, BOARD, version.encode("ascii"), SLOTS[slot], len(image), number,
                       0, sha256(image).digest(), bytes(8))


@dataclass(frozen=True)
class Image:
    slot: str
    version: str
    header: bytes
    body: bytes

    @property
    def digest(self) -> str:
        return sha256(self.body).hexdigest()


def verify_image(header: bytes, image: bytes, slot: str, pub: ec.EllipticCurvePublicKey) -> Image:
    require(len(header) == HEADER_LEN, "签名头长度错误")
    version = header[24:40].rstrip(b"\0").decode("ascii")
    require(_manifest(image, slot, version) == header[:SIGNED.size],
            f"{slot} 槽签名头、型号、版本、位置或固件摘要不匹配")
    signature = utils.encode_dss_signature(int.from_bytes(header[96:128], "big"),
                                            int.from_bytes(header[128:], "big"))
    try:
        pub.verify(signature, header[:SIGNED.size], PUBLIC_ALGORITHM)
    except InvalidSignature as e:
        raise ValueError(f"{slot} 槽固件签名无效") from e
    return Image(slot, version, header, image)


def verify(data: bytes, pub: ec.EllipticCurvePublicKey | None = None) -> dict[str, Image]:
    pub = public() if pub is None else pub
    raw_public(pub)
    require(2 * (HEADER_LEN + IMAGE_MIN) <= len(data) <= PACKAGE_MAX, "双槽升级包尺寸错误")
    cursor = 0
    result = {}
    for slot in ("A", "B"):
        header = data[cursor:cursor + HEADER_LEN]
        cursor += HEADER_LEN
        require(len(header) == HEADER_LEN and header[:8] == MAGIC, "需要完整的 STM32 REF 双槽升级包")
        length, = struct.unpack_from("<I", header, 44)
        require(IMAGE_MIN <= length <= IMAGE_MAX and cursor + length <= len(data), "应用长度无效")
        result[slot] = verify_image(header, data[cursor:cursor + length], slot, pub)
        cursor += length
    require(cursor == len(data), "升级包尾部存在额外数据")
    require(result["A"].version == result["B"].version, "A/B 槽版本不一致")
    return result


def create(a: bytes, b: bytes, version: str, key: ec.EllipticCurvePrivateKey) -> bytes:
    raw_public(key.public_key())
    images = {"A": a, "B": b}
    manifests = {slot: _manifest(image, slot, version) for slot, image in images.items()}
    package = bytearray()
    for slot, content in manifests.items():
        r, s = utils.decode_dss_signature(key.sign(content, PUBLIC_ALGORITHM))
        package.extend(content + r.to_bytes(32, "big") + s.to_bytes(32, "big") + images[slot])
    data = bytes(package)
    verify(data, key.public_key())
    return data


def _journal(seq: int, code: int) -> bytes:
    first = struct.pack("<4s7I24s", b"DRJ1", seq, 0, 0, code, 0xffffffff, 0, 0, bytes(24))
    return first + struct.pack("<II", zlib.crc32(first), 0xc001c0de)


def factory(boot: bytes, data: bytes, pub: ec.EllipticCurvePublicKey | None = None) -> bytes:
    """Return sectors 0..7 only. Does not read or write any physical board."""
    pub = public() if pub is None else pub
    active = verify(data, pub)["A"]
    require(0x188 < len(boot) <= BOOT_MAX, "Bootloader 长度超出 S0–S2")
    _check_vectors(boot, FLASH_BASE)
    require(raw_public(pub) in boot, "引导镜像内缺少本发行公钥")
    output = bytearray(b"\xff" * FACTORY_LEN)
    output[:len(boot)] = boot
    for seq, address in enumerate((0xc000, 0x10000), start=1):
        output[address:address + 64] = _journal(seq, version_code(active.version))
    offset = SLOTS["A"] - FLASH_BASE
    output[offset:offset + len(active.body)] = active.body
    trailer = offset + IMAGE_MAX
    output[trailer:trailer + HEADER_LEN] = active.header
    require(len(output) == FACTORY_LEN, "首刷镜像越界")
    verify_image(bytes(output[trailer:trailer + HEADER_LEN]),
                 bytes(output[offset:offset + len(active.body)]), "A", pub)
    return bytes(output)


def read_small(path: Path, limit: int = PACKAGE_MAX) -> bytes:
    with path.open("rb") as fp:
        data = fp.read(limit + 1)
    require(len(data) <= limit, f"文件超出 {limit} 字节上限")
    return data


def _write(path: Path, data: bytes) -> None:
    with path.open("xb") as fp:
        fp.write(data)
    require(read_small(path) == data, "输出文件回读错误")
    print(f"{path}  {len(data)} B  SHA-256 {sha256(data).hexdigest()}")


def cli() -> int:
    parser = argparse.ArgumentParser(description="Dummy REF 主控离线签名、校验与首次安装包生成")
    sub = parser.add_subparsers(dest="op", required=True)
    sign = sub.add_parser("sign", help="签署两个已正确链接的应用并验证")
    sign.add_argument("--key", type=Path, required=True, help="专用 DPAPI 签名密钥")
    sign.add_argument("--version", required=True)
    sign.add_argument("--a", type=Path, required=True)
    sign.add_argument("--b", type=Path, required=True)
    sign.add_argument("--out", type=Path, required=True)
    test = sub.add_parser("verify", help="离线校验 REF 双槽升级包")
    test.add_argument("package", type=Path)
    init = sub.add_parser("factory", help="制作首次 ST-Link 安装镜像，仅 S0–S7")
    init.add_argument("--boot", type=Path, required=True)
    init.add_argument("--package", type=Path, required=True)
    init.add_argument("--out", type=Path, required=True)
    check = sub.add_parser("check-factory", help="对照原始 Bootloader 与已签名应用校验初始包")
    check.add_argument("--boot", type=Path, required=True)
    check.add_argument("--package", type=Path, required=True)
    check.add_argument("file", type=Path)
    args = parser.parse_args()
    print("REF SPKI SHA-256", key_fingerprint(public()))
    if args.op == "sign":
        data = create(read_small(args.a, IMAGE_MAX), read_small(args.b, IMAGE_MAX),
                      args.version, load_signer(args.key))
        verify(data)
        _write(args.out, data)
    else:
        data = read_small(args.package)
    for item in verify(data).values():
        print(f"{item.slot}  v{item.version}  0x{SLOTS[item.slot]:08X}  "
              f"{len(item.body)} B  SHA-256 {item.digest}")
    if args.op == "verify":
        print(f"双槽签名与完整性校验通过，升级包 SHA-256 {sha256(data).hexdigest()}")
    if args.op in ("factory", "check-factory"):
        image = factory(read_small(args.boot, BOOT_MAX), data)
        if args.op == "factory":
            _write(args.out, image)
            print("仅限首次安装，首地址 0x08000000，禁止通过在线升级入口发送")
        else:
            require(read_small(args.file, FACTORY_LEN) == image, "初始镜像与引导及已签名应用不匹配")
            print(f"首刷镜像逐字节验证通过，SHA-256 {sha256(image).hexdigest()}")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(cli())
    except (OSError, ValueError, ImportError) as error:
        print(f"失败：{error}", file=sys.stderr)
        sys.exit(1)
