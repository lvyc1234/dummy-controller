"""Run real signed release data through the PC client and C loader in emulated flash."""
from pathlib import Path
from unittest.mock import patch
import sys
import test_boot as sim
import test_usb
from test_usb import cli, pack

def main():
    if not __debug__:
        raise RuntimeError("Run tests with assertions enabled")
    factory=Path(sys.argv[1]).read_bytes()
    assert len(factory)==512*1024
    images=pack.verify(pack.read_small(Path(sys.argv[2])))
    target=images["B"].version
    assert pack.version_code(target)>1000000
    sim.c=c=sim.compile_host(release=True)
    sentinel=bytes(range(256))*512
    initial=factory+b'\xff'*0x60000+sentinel
    for crash in (False,True):
        link=test_usb.FakeLink()
        link.trial_failure=crash
        c.restore(initial)
        assert c.reset(0)==0 and c.version()==1000000
        with patch('ref_usb.time.sleep',lambda n:None):
            if crash:
                try:
                    cli.update(link,images)
                except ValueError:
                    assert c.version()==1000000 and c.reason()==1 and c.active()==0
                else:
                    raise AssertionError("unexpected confirmation")
            else:
                link.lost='REF1 FINISH'
                after=cli.update(link,images)
                assert after.version==target and after.slot=='B' and after.previous=='1.0.0'
                assert sim.save()[0x20000:0x80000]==initial[0x20000:0x80000]
                assert cli.update(link).version=='1.0.0' and c.reason()==2
                assert cli.update(link).version==target and c.reason()==2
        assert sim.save()[0xe0000:]==sentinel
        assert sim.save()[:0xc000]==initial[:0xc000]
    print("PASS production A->B lost final ACK, B->A->B manual rollback and failed trial -> A; boot & S11 preserved")

if __name__=="__main__":
    main()
