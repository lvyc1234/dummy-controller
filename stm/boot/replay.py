"""Verify a release package by sending each signed image to the C loader in RAM.
No serial, SWD, signing key or physical target is used."""
from pathlib import Path
import argparse
import sys

ROOT=Path(__file__).resolve().parents[1]
sys.path[:0]=[str(ROOT/"tools"),str(ROOT/"tests"/"boot")]
import ref_package
import test_boot as sim


def expect(got,expected):
    if got!=expected:
        raise SystemExit(f"Expected {expected!r}, got {got!r}")


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("package",type=Path)
    ap.add_argument("--factory",type=Path)
    ap.add_argument("--boot",type=Path,default=ROOT/"boot/build/ref-boot.bin")
    args=ap.parse_args()
    data=ref_package.read_small(args.package,ref_package.PACKAGE_MAX)
    images=ref_package.verify(data)
    factory=ref_package.factory(args.boot.read_bytes(),data)
    if args.factory and args.factory.read_bytes()!=factory:
        raise SystemExit("Factory image mismatch")
    sim.c=c=sim.compile_host(release=True)
    flash=bytearray(b"\xff"*(1<<20))
    flash[:len(factory)]=factory
    c.restore(bytes(flash))
    expect(c.reset(0),0)
    expect(c.sequence(),2)
    expect(c.version(),sim.code(images["A"].version))
    print("Factory image boots A, sequence 2")
    for slot,img in images.items():
        # Start in blank recovery. A is the normal repair slot. Exercise B
        # separately with the production signature and B vector in flash.
        f=bytearray(b"\xff"*(1<<20))
        if slot=="B":
            base=sim.B-sim.BASE
            f[base:base+len(img.body)]=img.body
            f[base+sim.CAP:base+sim.CAP+160]=img.header
            f[0xc000:0xc040]=sim.record(1,active=1,version=sim.code(img.version))
            c.restore(bytes(f))
            expect(c.reset(0),1)
            expect(c.version(),sim.code(img.version))
            print(f"B {img.version} verified by production C loader ({len(img.body)} bytes)")
            continue
        c.restore(bytes(f))
        expect(c.reset(0),-1)
        expect(sim.start(img.header,2),sim.READY)
        for offset in range(0,len(img.body),512):
            block=img.body[offset:offset+512]
            expect(sim.data(offset,block,2),"REF1 OK "+str(offset+len(block)))
        expect(sim.cmd("REF1 FINISH",2),sim.REBOOT)
        expect(c.reset(0),0)
        expect(c.trial(),1)
        expect(c.reset(c.sequence()),0)
        expect(c.trial(),0)
        expect(c.version(),sim.code(img.version))
        print(f"A {img.version} recovery, upload and trial OK ({len(img.body)} bytes)")


if __name__=="__main__":
    main()
