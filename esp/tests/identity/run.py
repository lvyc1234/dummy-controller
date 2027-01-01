"""Windows host test. Requires MSVC, Python cryptography, ESP-IDF 6.1.1,
CMake and Ninja. Set IDF_PATH if using a standalone source checkout.
The two mbedtls wrapper headers select the software implementation.
Only ephemeral in-memory test keys are used and no private key is exported.
"""
import os, shutil, subprocess
from pathlib import Path
if os.name!='nt' or not __debug__:
    raise SystemExit('Run on Windows with MSVC and Python assertions enabled.')
here=Path(__file__).resolve().parent
root=here.parent.parent.parent
tools=root/'pio/packages'
build=here/'build'
sdk=Path(os.environ.get('IDF_PATH',tools/'framework-espidf'))
lib=sdk/'components/mbedtls/mbedtls'
build.mkdir(exist_ok=True)
env=os.environ.copy()
if os.name=='nt' and not shutil.which('cl'):
    finder = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
    vs = subprocess.check_output([finder, "-latest", "-products", "*", "-requires",
        "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath",
        "-utf8"]).decode("utf-8").strip()
    setup = Path(vs) / "VC/Auxiliary/Build/vcvars64.bat"
    result = subprocess.check_output(f'call "{setup}" >nul && set', shell=True,
                                     cwd=build, encoding="mbcs", errors="replace")
    env = dict(s.split("=", 1) for s in result.splitlines() if "=" in s and not s.startswith("="))
def tool(name,sub):
    p=tools/sub/(name+'.exe')
    return p if p.exists() else shutil.which(name) or name
cmake=tool('cmake','tool-cmake/bin')
ninja=tool('ninja','tool-ninja')
def run(*args):
    subprocess.run(args,env=env,cwd=build,check=True)
run(cmake,'-S',lib,'-B',build,'-G','Ninja',f'-DCMAKE_MAKE_PROGRAM={ninja}',
    f'-DCMAKE_C_FLAGS=-I"{here.as_posix()}"', '-DGEN_FILES=OFF','-DENABLE_PROGRAMS=OFF','-DENABLE_TESTING=OFF','-DMBEDTLS_FATAL_WARNINGS=OFF',
    '-DTF_PSA_CRYPTO_FATAL_WARNINGS=OFF','-DCMAKE_BUILD_TYPE=Release')
run(cmake,'--build',build,'--target','mbedx509','-j','6')

main=here.parent.parent/'main'
inc=[here,main,lib/'include',lib/'tf-psa-crypto/include',lib/'tf-psa-crypto/drivers/builtin/include']
exe=build/'test_identity.exe'
compiler=shutil.which('cl',path=next(v for k,v in env.items() if k.upper()=='PATH'))
run(compiler,'/nologo','/std:c11','/utf-8','/MD','/D_CRT_SECURE_NO_WARNINGS',
    *('/I'+str(i) for i in inc),main/'identity.c',here/'test_identity.c',
    build/'library/mbedx509.lib',*(build/'tf-psa-crypto').rglob('*.lib'),
    'ws2_32.lib','advapi32.lib','bcrypt.lib','/Fe:'+str(exe))
output=subprocess.check_output([exe],env=env,cwd=build,encoding='ascii')
from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from ipaddress import ip_address
from hashlib import sha256
import re
items=re.findall(r'([0-9a-f]{64}) ([0-9a-f]{64}) (\d+) (\d+)\n(-----BEGIN CERTIFICATE-----.*?-----END CERTIFICATE-----\n)',output,re.S)
assert len(items)==6
expected_v6=['fe80::7','fd00::7','2001:db8:1::7','2001:db8:2::7','2001:db8:3::7']
for case,(spki,der,key_len,cert_len,pem) in enumerate(items):
    cert=x509.load_pem_x509_certificate(pem.encode())
    key=cert.public_key()
    assert isinstance(key.curve,ec.SECP256R1)
    assert cert.subject==cert.issuer
    key.verify(cert.signature,cert.tbs_certificate_bytes,ec.ECDSA(hashes.SHA256()))
    assert sha256(key.public_bytes(serialization.Encoding.DER,serialization.PublicFormat.SubjectPublicKeyInfo)).hexdigest()==spki
    assert cert.fingerprint(hashes.SHA256()).hex()==der
    assert x509.oid.ExtendedKeyUsageOID.SERVER_AUTH in cert.extensions.get_extension_for_class(x509.ExtendedKeyUsage).value
    san=cert.extensions.get_extension_for_class(x509.SubjectAlternativeName).value
    names=['dummy-aabbcc.local']
    if case==2:names.append('a'*63+'.'+'b'*63)
    if case>=3:names.append('arm.local')
    ips=['192.0.2.7']+expected_v6 if case<=3 else ['fe80::7'] if case==4 else ['192.0.2.9']
    assert sorted(san.get_values_for_type(x509.DNSName))==sorted(names)
    assert set(san.get_values_for_type(x509.IPAddress))==set(map(ip_address,ips))
    assert len(san)==len(ips)+len(names)
    assert len(pem)+1==int(cert_len)<=1536 and int(key_len)<=256
    assert spki==items[0][0]
    print(f'case {case}: {len(san)} SANs, PEM incl NUL {cert_len} bytes, key incl NUL {key_len} bytes')
assert items[0][1]==items[1][1]
assert len(set(row[1] for row in items))==5
print('PASS: six signatures, DNS/IP SANs, SPKI, DER, private key matching, key reuse and corrupt storage rejection')
import sys
if len(sys.argv)>1:
    image=Path(sys.argv[1]).resolve()
    src=(main/'service.inc').read_text(encoding='utf8')
    (build/'service_host.inc').write_text('\n'.join(x for x in src.splitlines()
        if not x.startswith('#include') or 'package.h' in x),encoding='utf8')
    exe=build/'test_service.exe'
    run(compiler,'/nologo','/std:c11','/utf-8','/MD','/D_CRT_SECURE_NO_WARNINGS',
        *('/I'+str(i) for i in inc+[build]),here/'test_service.c',
        *(build/'tf-psa-crypto').rglob('*.lib'),
        'ws2_32.lib','advapi32.lib','bcrypt.lib','/Fe:'+str(exe))
    run(exe,image)
    # Either a real dual-slot REF package or an isolated, randomly generated
    # test fixture. Never load any release private key into the test runner.
    import struct
    refbuild=build/'ref-test'
    refbuild.mkdir(exist_ok=True)
    if len(sys.argv)>2:
        package=Path(sys.argv[2]).read_bytes()
        slot=160+struct.unpack_from('<I',package,44)[0]
        fixture=package[slot:]
        shutil.copyfile(main/'ref_release_key.h',refbuild/'ref_release_key.h')
    else:
        from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature
        testkey=ec.generate_private_key(ec.SECP256R1())
        xy=testkey.public_key().public_bytes(serialization.Encoding.X962,serialization.PublicFormat.UncompressedPoint)[1:]
        (refbuild/'ref_release_key.h').write_text('static const uint8_t ref_release_key[64]={'+
                                                ','.join(map(str,xy))+'};',encoding='ascii')
        raw=os.urandom(392703)
        hdr=struct.pack('<8s16s16sIIII32s8s',b'DMYREF01',b'DUMMY-F405RG',b'1.0.0',
                        0x08080000,len(raw),1000000,0,sha256(raw).digest(),bytes(8))
        rs=decode_dss_signature(testkey.sign(hdr,ec.ECDSA(hashes.SHA256())))
        fixture=hdr+b''.join(c.to_bytes(32,'big') for c in rs)+raw
    (refbuild/'fixture.bin').write_bytes(fixture)
    for x in ('ref_protocol.h','ref_bridge.inc'):
        shutil.copyfile(main/x,refbuild/x)
    exe=refbuild/'test_ref.exe'
    run(compiler,'/nologo','/std:c11','/utf-8','/MD','/D_CRT_SECURE_NO_WARNINGS',
        *('/I'+str(i) for i in [refbuild,build]+inc),here/'test_ref.c',
        *(build/'tf-psa-crypto').rglob('*.lib'),
        'ws2_32.lib','advapi32.lib','bcrypt.lib','/Fe:'+str(exe))
    run(exe,refbuild/'fixture.bin')
