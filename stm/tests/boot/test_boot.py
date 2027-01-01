"""Offline REF boot tests. Compiles the production C state machine with a
simulated 1 MiB flash and ephemeral test key. Never touches the release key."""
from pathlib import Path
import binascii
import ctypes as ct
import hashlib
import importlib.util
import os
import shutil
import struct
import subprocess
import sys
import unittest

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, utils

HERE = Path(__file__).resolve().parent
BOOT = HERE.parents[1] / "boot"
OUT = HERE / "build"
BASE, A, B = 0x08000000, 0x08020000, 0x08080000
J1, J2 = 0x0800c000, 0x08010000
CAP = 0x5fe00
ENTER = "!REF UPDATE ISOLATED"
READY = "REF1 READY"
REBOOT = "REF1 REBOOT"
KEY = ec.generate_private_key(ec.SECP256R1())
PUB = KEY.public_key().public_bytes(serialization.Encoding.X962,
    serialization.PublicFormat.UncompressedPoint)[1:]


def compile_host(release=False):
    OUT.mkdir(exist_ok=True)
    if not release:
        (OUT/"release_key.h").write_text(
            "static const unsigned char ref_release_key[64]={"+",".join(map(str,PUB))+"};\n",
            encoding="ascii")
    spec = importlib.util.spec_from_file_location("bootbuild",BOOT/"build.py")
    build = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(build)
    cc = os.environ.get("HOST_CC") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        raise SystemExit("Set HOST_CC to the path of a host GCC or Clang compiler")
    env = os.environ.copy()
    env["PATH"] = str(Path(cc).parent)+os.pathsep+env["PATH"]
    lib = OUT/(("boot-release" if release else "boot-tests")+(".dll" if os.name=="nt" else ".so"))
    cmd = [cc,"-std=gnu11","-shared","-O2","-fPIC","-Wall","-Wextra",
           "-Wno-unknown-pragmas",*([] if release else ["-I"+str(OUT)]),*build.COMMON,
           *["-I"+str(p) for p in build.INCLUDE], *build.VERIFY,
           str(HERE/"simulator.c"),"-o",str(lib)]
    if os.name=="nt":
        cmd+=["-ladvapi32","-static-libgcc"]
    subprocess.run(cmd,env=env,cwd=BOOT,check=True)
    obj = ct.CDLL(str(lib))
    obj.wire.argtypes = [ct.c_uint,ct.c_char_p,ct.c_size_t]
    obj.wire.restype = ct.c_char_p
    for func in ["sequence","version","previous","latest"]:
        getattr(obj,func).restype=ct.c_uint
    obj.reset.argtypes=[ct.c_uint]
    obj.tick.argtypes=[ct.c_uint]
    return obj


def code(v):
    major,minor,patch=map(int,v.split("."))
    return major*1000000+minor*1000+patch


def record(seq,active=0,version=1000000,state=0,alt=0xffffffff,previous=0,reason=0):
    raw=struct.pack("<4s7I24s",b"DRJ1",seq,state,active,version,alt,previous,reason,b"")
    return raw+struct.pack("<II",binascii.crc32(raw),0xc001c0de)


def signed(head):
    der=KEY.sign(head,ec.ECDSA(hashes.SHA256()))
    r,s=utils.decode_dss_signature(der)
    return head+r.to_bytes(32,"big")+s.to_bytes(32,"big")


def image(base,ver="1.0.1",size=4101,marker=None,sp=0x20020000,pc=None,board=b"DUMMY-F405RG",
          flags=0,tag=b"DMYREF01",reserved=b"",vcode=None):
    body=bytearray((i*115+7)&255 for i in range(size))
    struct.pack_into("<II",body,0,sp,base+0x189 if pc is None else pc)
    m=b"DMYREF01:"+ver.encode()+b"\0" if marker is None else marker
    body[500:500+len(m)]=m
    head=struct.pack("<8s16s16sIIII32s8s",tag,board,ver.encode(),base,len(body),
                     code(ver) if vcode is None else vcode,flags,hashlib.sha256(body).digest(),reserved)
    return signed(head),bytes(body)


def scenario():
    f=bytearray(b"\xff"*(1<<20))
    f[:0xc000]=b"\x5a"*0xc000
    f[0xe0000:]=b"\x9d"*0x20000
    h,b=image(A,"1.0.0")
    f[A-BASE:A-BASE+len(b)]=b
    f[A-BASE+CAP:A-BASE+CAP+160]=h
    for address,seq in [(J1,1),(J2,2)]:
        f[address-BASE:address-BASE+64]=record(seq)
    return bytes(f)


def save():
    buf=ct.create_string_buffer(1<<20)
    c.backup(buf)
    return buf.raw


def rx(data,port=1):
    return c.wire(port,data,len(data)).decode("ascii")


def cmd(line,port=1):
    return rx(line.encode("ascii")+b"\n",port)


def start(h,port=1):
    return cmd("REF1 START "+h.hex(),port)


def data(pos,body,port=1):
    return cmd(f"REF1 DATA {pos} "+body.hex(),port)


class BootTest(unittest.TestCase):
    def setUp(self):
        c.restore(initial)
        self.assertEqual(c.reset(0),0)
        self.assertEqual(c.version(),1000000)
        self.assertFalse(c.trial())
        self.assertEqual(cmd("?REF"),"")
        self.assertEqual(cmd(ENTER),READY)
        self.assertEqual(cmd("?REF"),"REF1 A 1.0.0 - boot 0")

    def tearDown(self):
        f=save()
        self.assertEqual(f[:0xc000],initial[:0xc000])
        self.assertEqual(f[0xe0000:],initial[0xe0000:])

    def chunks(self,body,port=1,chunk=512):
        for offset in range(0,len(body),chunk):
            block=body[offset:offset+chunk]
            self.assertEqual(data(offset,block,port),"REF1 OK "+str(offset+len(block)))

    def publish(self,base=B,version="1.0.1",port=1):
        h,b=image(base,version)
        self.assertEqual(start(h,port),READY)
        self.chunks(b,port)
        self.assertEqual(cmd("REF1 FINISH",port),REBOOT)
        self.assertTrue(c.reboot())

    def confirm(self,slot):
        self.assertEqual(c.reset(0),slot)
        self.assertTrue(c.trial())
        self.assertEqual(c.reset(c.sequence()),slot)
        self.assertFalse(c.trial())

    def test_dual_link_update_and_manual_rollback(self):
        self.publish(port=2)
        self.confirm(1)
        self.assertEqual((c.version(),c.previous(),c.reason()),(1000001,1000000,0))
        self.assertEqual(cmd(ENTER),READY)
        self.assertEqual(cmd("?REF"),"REF1 B 1.0.1 1.0.0 boot 0")
        self.assertEqual(cmd("REF1 ROLLBACK"),REBOOT)
        self.confirm(0)
        self.assertEqual((c.version(),c.previous(),c.reason()),(1000000,1000001,2))
        self.assertEqual(cmd(ENTER),READY)
        self.publish(version="1.1.0")
        self.confirm(1)
        self.assertEqual(cmd(ENTER),READY)
        self.publish(A,"2.0.7")
        self.confirm(0)
        self.assertEqual((c.version(),c.previous(),c.reason()),(2000007,1001000,0))

    def test_trial_crash_and_wrong_confirmation(self):
        self.publish()
        pending=save()
        for bad in (0,2,100,0xffffffff):
            c.restore(pending)
            self.assertEqual(c.reset(0),1)
            self.assertTrue(c.trial())
            self.assertEqual(c.reset(bad),0)
            self.assertEqual((c.trial(),c.version(),c.previous(),c.reason()),(0,1000000,0,1))
            self.assertEqual(cmd(ENTER),READY)
            self.assertEqual(cmd("REF1 ROLLBACK"),"REF1 ERR PREVIOUS")

    def test_damaged_latest_trial_record_does_not_repeat_trial(self):
        self.publish()
        self.assertEqual(c.reset(0),1)
        f=bytearray(save())
        f[c.latest()-BASE+32]^=1
        c.restore(bytes(f))
        self.assertEqual(c.reset(0),0)
        self.assertEqual((c.trial(),c.version(),c.reason()),(0,1000000,1))

    def test_reject_headers_before_erasing(self):
        h,_=image(B)
        bad=[h[:-1]+bytes([h[-1]^1]),h[:-1],h+b"\0",image(A)[0]]
        for args in (dict(tag=b"WRONG"),dict(board=b"DUMMY-F407"),dict(reserved=b"x"),
                     dict(size=4095),dict(size=CAP+1),dict(vcode=8),dict(flags=1),
                     dict(ver="1.00.1"),dict(ver="0.0.0"),dict(ver="1.1000.1")):
            bad.append(image(B,**args)[0])
        for h in bad:
            self.assertEqual(start(h),"REF1 ERR HEADER")
        self.assertEqual(start(image(B,"1.0.0")[0]),"REF1 ERR VERSION")
        self.assertEqual(start(image(B,"0.9.9")[0]),"REF1 ERR VERSION")
        self.assertEqual(c.writecount(),0)
        self.assertEqual(save(),initial)

    def test_bad_payload_vector_marker_or_checksum(self):
        for args in (dict(sp=0x20000000),dict(sp=0x20020008),dict(sp=0x2001fffc),
                     dict(pc=B+0x188),dict(pc=B+3),dict(pc=B+4103),dict(pc=A+0x189),
                     dict(marker=b""),dict(marker=b"DMYREF01:1.0.0\0"),
                     dict(marker=b"DMYREF01:1.0.1\0DMYREF01:1.0.1\0"),{}):
            h,b=image(B,**args)
            if not args:
                b=b[:-1]+bytes([b[-1]^1])
            self.assertEqual(start(h),READY)
            self.chunks(b)
            self.assertEqual(cmd("REF1 FINISH"),"REF1 ERR VERIFY")
            self.assertEqual(c.reset(0),0)
            self.assertEqual(cmd(ENTER),READY)

    def test_independent_buffers_and_arbitration(self):
        self.assertEqual(rx(b"?RE",1),"")
        self.assertEqual(rx(b"?REF\r\n",2),"REF1 A 1.0.0 - boot 0")
        self.assertEqual(rx(b"F\n",1),"REF1 A 1.0.0 - boot 0")
        self.assertEqual(rx(b"A"*1060+b"\n",2),"REF1 ERR LINE")
        self.assertEqual(rx(b"?REF\r\0\n",2),"REF1 ERR LINE")
        self.assertEqual(rx(b"!REF UPDATE ISO"),"")
        c.tick(2100)
        self.assertEqual(rx(b"LATED\n"),"")
        self.assertEqual(cmd("REF1 ROLLBACK"),"REF1 ERR PREVIOUS")
        h,b=image(B)
        self.assertEqual(start(h,2),READY)
        self.assertEqual(cmd("?REF"),"REF1 A 1.0.0 - upload 0")
        for line in ("!STOP","!DISABLE","#ZG STOP","?ZG"):
            self.assertEqual(cmd(line),"")
        for line in (ENTER,"REF1 ROLLBACK","REF1 ABORT","REF1 DATA 0 00","REF1 FINISH"):
            self.assertEqual(cmd(line),"REF1 ERR BUSY")
        self.assertEqual(start(h,2),"REF1 ERR BUSY")
        self.assertEqual(cmd("REF1 FINISH",2),"REF1 ERR SIZE")
        self.assertEqual(data(5,b[:10],2),"REF1 ERR OFFSET")
        self.assertEqual(data(0,b[:513],2),"REF1 ERR DATA")
        self.assertEqual(cmd("REF1 DATA 0 0Z",2),"REF1 ERR DATA")
        self.assertEqual(cmd("REF1 DATA 0 F",2),"REF1 ERR DATA")
        self.assertEqual(cmd("REF1 DATA 0 ",2),"REF1 ERR DATA")
        self.assertEqual(c.written(),0)
        frame=b"REF1 DATA 0 "+b[:512].hex().upper().encode()+b"\r\n"
        for i in range(0,len(frame),64):
            self.assertEqual(rx(frame[i:i+64],2),"" if i+64<len(frame) else "REF1 OK 512")
        self.assertEqual(data(0,b[:512],2),"REF1 ERR OFFSET")
        self.assertEqual(cmd("REF1 ABORT",2),"REF1 ABORTED")
        self.assertTrue(c.reboot())
        self.assertEqual(c.reset(0),0)
        self.assertEqual(save()[A-BASE:B-BASE],initial[A-BASE:B-BASE])

    def test_idle_and_stream_timeouts(self):
        c.tick(59999)
        self.assertFalse(c.reboot())
        self.assertEqual(cmd("?REF"),"REF1 A 1.0.0 - boot 0")
        c.tick(1)
        self.assertTrue(c.reboot())
        self.assertEqual(c.reset(0),0)
        self.assertEqual(cmd(ENTER),READY)
        h,b=image(B)
        self.assertEqual(start(h),READY)
        c.tick(29999)
        self.assertEqual(c.owner(),1)
        c.tick(1)
        self.assertTrue(c.reboot())
        self.assertEqual(c.reset(0),0)
        self.assertEqual(cmd(ENTER),READY)
        self.assertEqual(start(h),READY)
        for i in range(23):
            self.assertEqual(data(i,b[i:i+1]),"REF1 OK "+str(i+1))
            c.tick(25000)
        self.assertFalse(c.reboot())
        self.assertEqual(data(23,b[23:24]),"REF1 OK 24")
        c.tick(25000)
        self.assertTrue(c.reboot())

    def test_no_valid_slot_recovery(self):
        for damaged in ("images","journals"):
            f=bytearray(initial)
            if damaged=="images":
                f[A-BASE+800]^=1
            else:
                f[J1-BASE:A-BASE]=b"\xff"*(A-J1)
            c.restore(bytes(f))
            self.assertEqual(c.reset(0),-1)
            self.assertEqual(cmd("?REF"),"REF1 B 0.0.0 - recovery 0")
            self.assertEqual(cmd(ENTER),READY)
            c.tick(70000)
            self.assertFalse(c.reboot())
            self.publish(A,"1.0.2")
            self.confirm(0)
            self.assertEqual((c.version(),c.previous()),(1000002,0))

    def test_auto_rollback_of_damaged_confirmed_image(self):
        self.publish()
        self.confirm(1)
        f=bytearray(save())
        f[B-BASE+800]^=1
        c.restore(bytes(f))
        self.assertEqual(c.reset(0),0)
        self.assertEqual((c.reason(),c.previous()),(1,0))

    def test_journal_rollover_and_sequence_wrap(self):
        f=bytearray(initial)
        f[J1-BASE:A-BASE]=bytes(A-J1)
        f[J2-BASE:J2-BASE+64]=record(0xffffffff)
        c.restore(bytes(f))
        self.assertEqual(c.reset(0),0)
        self.assertEqual(cmd(ENTER),READY)
        self.publish()
        self.confirm(1)
        self.assertEqual(c.version(),1000001)
        self.assertEqual(c.sequence(),5)

    def test_maximum_length_and_unaligned_chunks(self):
        h,b=image(B,"999.999.999",size=CAP)
        self.assertEqual(start(h,2),READY)
        self.chunks(b,2,511)
        self.assertEqual(cmd("REF1 FINISH",2),REBOOT)
        self.confirm(1)
        self.assertEqual(c.version(),999999999)

    def test_power_loss_and_write_failures(self):
        h,b=image(B)
        def transmit():
            result=start(h)
            if result!=READY:
                return result
            for i in range(0,len(b),512):
                result=data(i,b[i:i+512])
                if not result.startswith("REF1 OK "):
                    return result
            return cmd("REF1 FINISH")
        self.assertEqual(transmit(),REBOOT)
        pending=save()
        count=c.writecount()
        self.assertEqual(count,17) # log body + commit, 3 erase, 9 chunks, manifest, log body + commit
        for kind in (1,2,3,4): # partial power loss, partial error, complete power loss, complete error
            for i in range(count):
                c.restore(initial)
                self.assertEqual(c.reset(0),0)
                self.assertEqual(cmd(ENTER),READY)
                c.inject(i,kind)
                response=transmit()
                if kind in (1,3):
                    self.assertEqual(response,"POWER")
                else:
                    self.assertTrue(response.startswith("REF1 ERR") or response==REBOOT)
                after=save()
                self.assertEqual(after[A-BASE:B-BASE],initial[A-BASE:B-BASE])
                slot=c.reset(0)
                if i==count-1 and kind in (3,4) or i==1 and kind==4:
                    self.assertEqual(slot,1)
                    self.assertTrue(c.trial())
                    self.assertEqual(c.reset(0),0)
                else:
                    self.assertEqual(slot,0)
        for i in range(4): # committing both TRYING records
            for kind in (1,3):
                c.restore(pending)
                c.inject(i,kind)
                self.assertEqual(c.reset(0),-2)
                slot=c.reset(0)
                if slot==1:
                    self.assertTrue(c.trial())
                    self.assertEqual(c.reset(0),0)
                else:
                    self.assertEqual(slot,0)

    def test_power_loss_during_confirmation(self):
        self.publish()
        self.assertEqual(c.reset(0),1)
        seq=c.sequence()
        snapshot=save()
        for kind in (1,3):
            for i in (0,1):
                c.restore(snapshot)
                c.inject(i,kind)
                self.assertEqual(c.reset(seq),-2)
                self.assertEqual(c.reset(0),1 if kind==3 and i==1 else 0)
                self.assertFalse(c.trial())


def setUpModule():
    global c,initial
    c=compile_host()
    initial=scenario()


if __name__=="__main__":
    unittest.main(verbosity=2)
