"""Exercise an actual signed REF update in simulated flash. No device access."""
from pathlib import Path
import argparse
import hashlib
import sys

import test_boot as sim

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/'tools'))
import ref_package as pkg


def replay(active, backup, running, target):
    packages = [pkg.verify(pkg.read_small(p)) for p in (backup, running, target)]
    other = 'B' if active == 'A' else 'A'
    old, keep, update = [p[s] for p, s in zip(packages, (other, active, other))]
    before, now, new = [sim.code(i.version) for i in (old, keep, update)]
    assert before < now < new
    slot = int(active == 'B')
    base = [sim.A-sim.BASE, sim.B-sim.BASE]
    write, preserve = base[1-slot], base[slot]
    sim.c = c = sim.compile_host(release=True)
    buf = bytearray(b'\xff'*(1 << 20))
    buf[:0xc000] = b'\x55'*0xc000
    buf[0xe0000:] = b'\x9a'*0x20000
    for address, img in [(preserve, keep), (write, old)]:
        buf[address:address+len(img.body)] = img.body
        buf[address+sim.CAP:address+sim.CAP+160] = img.header
    for seq, at in enumerate([0xc000, 0x10000], start=11):
        buf[at:at+64] = sim.record(seq, active=slot, version=now, alt=1-slot, previous=before)
    initial = bytes(buf)

    def check():
        flash = sim.save()
        for a, b in [(preserve, preserve+0x60000), (0, 0xc000), (0xe0000, 0x100000)]:
            assert flash[a:b] == initial[a:b]

    def send(n):
        c.restore(initial)
        assert c.reset(0) == slot and c.version() == now and c.previous() == before
        assert sim.cmd(sim.ENTER, 2) == sim.READY
        assert sim.start(update.header, 2) == sim.READY
        for pos in range(0, n, 512):
            data = update.body[pos:min(pos+512, n)]
            assert sim.data(pos, data, 2) == 'REF1 OK '+str(pos+len(data))

    size = len(update.body)
    for n in sorted({0, 512, size//2, size-1, size, *range(0x20000, size, 0x20000)}):
        send(n)
        assert c.reset(0) == slot and c.version() == now
        check()
        print('PASS interruption at', n, 'bytes, retained', active, keep.version)
    send(size)
    assert sim.cmd('REF1 FINISH', 2) == sim.REBOOT
    pending = sim.save()
    assert pending[write:write+size] == update.body
    assert c.reset(0) == 1-slot and c.trial() and c.version() == now and c.previous() == new
    assert c.reset(0) == slot and c.reason() == 1 and c.version() == now
    check()
    print('PASS trial crash, rolled back to', active, keep.version)
    c.restore(pending)
    assert c.reset(0) == 1-slot and c.trial() and c.reset(c.sequence()) == 1-slot and not c.trial()
    assert c.version() == new and c.previous() == now and c.reason() == 0
    check()
    assert sim.cmd(sim.ENTER, 2) == sim.READY and sim.cmd('REF1 ROLLBACK', 2) == sim.REBOOT
    assert c.reset(0) == slot and c.trial() and c.reset(c.sequence()) == slot and not c.trial()
    assert c.version() == now and c.previous() == new and c.reason() == 2
    check()
    print('PASS UART4 trial confirm and manual rollback, original application, boot and S11 preserved')
    for f in (backup, running, target):
        print(f.name, hashlib.sha256(f.read_bytes()).hexdigest())


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('assertions required')
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('active', choices=['A', 'B'])
    for name in ('backup', 'running', 'target'):
        cli.add_argument(name, type=Path)
    replay(**vars(cli.parse_args()))
