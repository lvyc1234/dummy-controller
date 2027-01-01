"""Desktop USB protocol against the real C bootloader. No serial/board access."""
from pathlib import Path
import sys
import unittest
from unittest.mock import patch
from types import SimpleNamespace
import test_boot as sim

sys.path.insert(0,str(Path(__file__).resolve().parents[2]/"tools"))
import ref_package as pack
import ref_usb as cli


def version(n):
    return f"{n//1000000}.{n//1000%1000}.{n%1000}" if n else "-"


class FakeLink:
    app=True
    lost=None
    closed=0
    data=0
    trial_failure=False

    def close(self):
        self.closed+=1

    def exchange(self,command,timeout):
        c=sim.c
        if self.app:
            if command=="?REF":
                return f"REF1 {'AB'[c.active()]} {version(c.version())} {version(c.previous())} idle {c.reason()}"
            assert command==cli.ENTER
            self.app=False
            assert sim.cmd(command,2)==sim.READY
            return sim.REBOOT
        response=sim.cmd(command,2)
        if response.startswith("REF1 ERR"):
            raise cli.Rejected(response)
        if command.startswith("REF1 DATA "):
            self.data+=1
        if c.reboot():
            c.reset(0)
            if c.trial():
                c.reset(0 if self.trial_failure else c.sequence())
            self.app=bool(c.version())
        if self.lost and command.startswith(self.lost):
            self.lost=None
            raise TimeoutError("dropped")
        return response


class Tests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        sim.c=sim.compile_host()
        cls.package=b"".join(b"".join(sim.image(base,"1.0.1",11557)) for base in (sim.A,sim.B))
        cls.images=pack.verify(cls.package,sim.KEY.public_key())
        cls.initial=sim.scenario()

    def setUp(self):
        self.link=FakeLink()
        sim.c.restore(self.initial)
        self.assertEqual(sim.c.reset(0),0)
        sleepy=patch("ref_usb.time.sleep",lambda n:None)
        sleepy.start()
        self.addCleanup(sleepy.stop)

    def test_normal(self):
        confirmed=[]
        state=cli.update(self.link,self.images,progress=lambda n,t:confirmed.append((n,t)))
        self.assertEqual((state.slot,state.previous),("B","1.0.0"))
        self.assertEqual(confirmed[-1],(11557,11557))
        self.assertEqual(self.link.closed,2)
        with self.assertRaises(ValueError):
            cli.update(self.link,self.images)
        state=cli.update(self.link)
        self.assertEqual((state.slot,state.version,state.reason),("A","1.0.0",2))
        self.assertEqual(sim.save()[0xe0000:],self.initial[0xe0000:])

    def test_final_ack_lost(self):
        self.link.lost="REF1 FINISH"
        self.assertEqual(cli.update(self.link,self.images).version,"1.0.1")

    def test_data_ack_lost(self):
        self.link.lost="REF1 DATA"
        with self.assertRaises(TimeoutError):
            cli.update(self.link,self.images)
        self.assertEqual(self.link.data,1)
        self.assertEqual(sim.c.version(),1000000)
        self.assertEqual(sim.c.owner(),0)

    def test_bad_boot(self):
        self.link.trial_failure=True
        with self.assertRaises(ValueError):
            cli.update(self.link,self.images)
        self.assertEqual(sim.c.reason(),1)
        self.assertEqual(sim.c.version(),1000000)

    def test_recovery(self):
        self.link.app=False
        sim.c.restore(b"\xff"*(1<<20))
        self.assertEqual(sim.c.reset(0),-1)
        self.assertEqual(cli.update(self.link,self.images,recover=True).slot,"A")

    def test_uid(self):
        a=SimpleNamespace(device="COM8",serial_number="AABBCCDD1122")
        b=SimpleNamespace(device="COM9",serial_number="AABBCCDD1133")
        with patch("ref_usb.ports",return_value=[a,b]) as p,patch("serial.Serial") as openusb:
            with self.assertRaises(ValueError):
                cli.Link().connect()
            link=cli.Link("com8")
            link.connect()
            self.assertEqual(link.uid,a.serial_number)
            link.close()
            p.return_value=[b]
            with self.assertRaises(OSError):
                link.connect()
            a.device="COM22"
            p.return_value=[b,a]
            link.connect()
            self.assertEqual(openusb.call_args[0][0],"COM22")

    def test_refuse(self):
        for data in [self.package+b"!",self.package[:-1],self.package[1:],self.package[::-1]]:
            with self.assertRaises(ValueError):
                pack.verify(data,sim.KEY.public_key())
        with self.assertRaises(ValueError):
            cli.update(self.link)
        for msg in ("REF1 A 1.2.3 - idle 9","REF1 A 0.0.0 - idle 0","REF1 A 1.2.3 - bad 0"):
            with self.assertRaises(ValueError):
                cli.Status.parse(msg)


if __name__=="__main__":
    unittest.main(verbosity=2,buffer=True)
