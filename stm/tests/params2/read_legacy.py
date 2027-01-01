"""Read the supplied Core-STM32F4-fw_RTX_30v2.bin offline.

All offsets are file offsets for the two SHA-256 identities below.  The motor
image is identified separately, not used as a second copy of main parameters.
This only reads local files and does not talk to the board.
"""
import hashlib
import json
import struct
import sys
from pathlib import Path


def require(ok, detail):
    if not ok:
        raise ValueError(detail)


def verify(folder, name, digest):
    data = (folder / name).read_bytes()
    require(hashlib.sha256(data).hexdigest() == digest, name + ' differs from audited build')
    return data


def report(folder):
    main_digest = "d757f546fa3a52c8422f104717e8a0e6bea343ca50d0552bfc644129f6e6341d"
    driver_digest = "328c7b8abb804ebda68aa04f7814252bba762efd352599b33b34213b74b155d0"
    image = verify(folder, 'Core-STM32F4-fw_RTX_30v2.bin', main_digest)
    drive = verify(folder, 'Ctrl-Step-STM32-fw2.bin', driver_digest)
    base = 0x08000000

    def word(i):
        return struct.unpack_from('<I', image, i)[0]

    def half(i):
        return struct.unpack_from('<H', image, i)[0]

    def number(i):
        return round(struct.unpack_from('<f', image, i)[0], 7)

    def pc(i):
        return (i + 4) & ~3

    def ldr(i):
        h = half(i)
        require(h & 0xf800 == 0x4800, f'expected LDR literal at {i:x}')
        return pc(i) + ((h & 255) << 2)

    def vldr(i, dest):
        t, u = half(i), half(i + 2)
        require(t & 0xffbf == 0xed9f and u & 0xf00 == 0xa00, f'expected VLDR literal at {i:x}')
        require((u >> 12) * 2 + ((t >> 6) & 1) == dest, f'expected s{dest} at {i:x}')
        return number(pc(i) + ((u & 255) << 2))

    def vmov(i, dest):
        t, u = half(i), half(i + 2)
        require(t & 0xffb0 == 0xeeb0 and u & 0xff0 == 0xa00, f'expected VMOV immediate at {i:x}')
        require((u >> 12) * 2 + ((t >> 6) & 1) == dest, f'expected s{dest} at {i:x}')
        imm = ((t & 15) << 4) | (u & 15)
        exponent = (imm >> 4) & 7
        return (-1 if imm & 128 else 1) * (16 + (imm & 15)) * 2.0**((exponent ^ 4) - 7)

    def branch(i):
        h, l = half(i), half(i + 2)
        require(h & 0xf800 == 0xf000 and l & 0xd000 == 0xd000, f'expected BL at {i:x}')
        sign = (h >> 10) & 1
        a = 1 ^ ((l >> 13) & 1) ^ sign
        b = 1 ^ ((l >> 11) & 1) ^ sign
        return i + 4 - (sign << 24) + (a << 23) + (b << 22) + ((h & 1023) << 12) + ((l & 2047) << 1)

    require(word(4) == base + 0x21e11 and branch(0x21e3e) == 0x302a4, "reset path")
    require(word(ldr(0x302c6)) <= base + 0x428a4 < word(ldr(0x302c8)), "startup table")
    require(word(0x428a4) == base + 0x139e5 and branch(0x13a50) == 0x11560, "global initialization")
    instance = word(ldr(0x13a26))
    for string_insn, token, call, target in [
            (0x13d7e, b'HOME', 0x13d92, 0x121c0), (0x14400, b'HOME', 0x14412, 0x121c0),
            (0x13f90, b'RESET', 0x13fa2, 0x12294), (0x1457c, b'RESET', 0x1458e, 0x12294)]:
        name = word(ldr(string_insn)) - base
        require(image[name:name+len(token)] == token, "command name")
        require(word(ldr(call - 2)) == instance and branch(call) == target, "command receiver")

    # r5 = 0 before the first inverse flag; r9 = 2 before J2; s17 holds 180 deg.
    require(half(0x1158e) == 0x2500 and half(0x116a8) == 0x462b, 'first direction')
    require(word(0x115be) == 0x0902f04f and half(0x116d8) == 0x464a, 'second joint')
    top = vldr(0x1157e, 17)
    rows = []
    for joint, (call, ratio, lower, upper) in enumerate([
            (0x116bc, 0x116b2, 0x116ae, 0x116aa), (0x116de, 0x116d2, 0x116ce, 0x116ca),
            (0x11700, 0x116f0, 0x116ec, None), (0x11722, 0x11712, 0x1170e, None),
            (0x11744, 0x11738, 0x11734, 0x11730), (0x11766, 0x1175a, 0x11752, None)], 1):
        require(branch(call) == 0xf95c, 'axis constructor')
        if joint != 2:
            require(half(call-6) == 0x2200 + joint, 'joint ID')
        inverse = 0 if joint == 1 else half(call-8) - 0x2300
        require(inverse in (0, 1), 'direction flag')
        reduction = vmov(ratio, 0) if joint == 6 else vldr(ratio, 0)
        lo, hi = vldr(lower, 1), top if upper is None else vldr(upper, 2)
        rows.append(dict(id=joint, constructor_call=hex(call), inverse=bool(inverse),
                         signed_ratio=int(reduction) * (-1 if inverse else 1), limits_deg=[lo, hi]))

    require(branch(0x117c2) == 0xfe2c, 'geometry')
    zero = vldr(0x121c6, 5)
    require(branch(0x121f6) == branch(0x122ca) == 0x11a34, 'MoveJ')
    return dict(core_bytes=len(image), core_sha256=main_digest,
                driver_bytes=len(drive), driver_sha256=driver_digest,
                note='Offline image only. Physical hardware and installed firmware not verified.',
                instance=hex(instance), axes=rows,
                solver_mm=[round(1000*vldr(0x117bc-i*4, i), 3) for i in range(6)],
                rest_deg=[0, number(ldr(0x11582)), top, 0, 0, 0],
                home_deg=[zero, zero, vldr(0x121ca, 2), zero, zero, zero],
                default_speed=number(ldr(0x11584)), home_speed=vmov(0x121d2, 14),
                rest_speed=vmov(0x122b6, 14),
                acceleration_bases=[number(ldr(i)) for i in (0x11594, 0x11586, 0x11586,
                                                             0x11592, 0x11592, 0x11586)],
                acceleration_low_high=[number(ldr(0x11576)), number(ldr(0x1157a))])


if __name__ == '__main__':
    print(json.dumps(report(Path(sys.argv[1])), indent=2))
