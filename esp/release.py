"""Offline Dummy V2 distributor. Private signing keys stay outside the project."""
from pathlib import Path
import hashlib,struct,sys,re
from cryptography.hazmat.primitives.asymmetric import ec,utils
from cryptography.hazmat.primitives import hashes,serialization
root=Path(__file__).resolve().parent
header=root/'main/release_key.h'
model=b'DUMMY-V2-PICO-D4'
magic=b'DUMMYAB1'
def public(k):
    return k.public_key().public_bytes(serialization.Encoding.X962,serialization.PublicFormat.UncompressedPoint)
def init(path):
    import win32crypt
    if header.exists() or path.exists(): raise ValueError('Key already exists')
    k=ec.generate_private_key(ec.SECP256R1())
    raw=k.private_bytes(serialization.Encoding.DER,serialization.PrivateFormat.PKCS8,serialization.NoEncryption())
    with path.open('xb') as f:f.write(win32crypt.CryptProtectData(raw,None,None,None,None,1))
    header.write_text('static const uint8_t release_key[65]={'+','.join('0x%02x'%v for v in public(k))+'};\n')
def pub():
    return bytes(int(i,16) for i in re.findall(r'0x([a-f0-9]{2})',header.read_text()))
def desc(img):
    if not (65536<=len(img)<=0x1e0000 and img[0]==233 and img[12:14]==b'\0\0' and img[23]==1
            and img[32:36]==bytes.fromhex('3254cdab') and img[80:112]==b'dummy_secure'.ljust(32,b'\0')
            and hashlib.sha256(img[:-32]).digest()==img[-32:]):raise ValueError('Wrong ESP image')
    version=img[48:80].rstrip(b'\0')
    if not re.fullmatch(rb'(0|[1-9]\d{0,3})(\.(0|[1-9]\d{0,3})){2}',version):raise ValueError('version')
    return struct.pack('<8s16s32sII32s',magic,model,version,len(img),1,hashlib.sha256(img).digest())
def check(data):
    h=desc(data[160:])
    if h!=data[:96]:raise ValueError('Manifest mismatch')
    signature=utils.encode_dss_signature(*[int.from_bytes(data[i:i+32],'big') for i in (96,128)])
    ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(),pub()).verify(signature,h,ec.ECDSA(hashes.SHA256()))
    return data[24:56].rstrip(b'\0').decode()
def sign(path,source,out):
    import win32crypt
    k=serialization.load_der_private_key(win32crypt.CryptUnprotectData(path.read_bytes(),None,None,None,1)[1],None)
    if public(k)!=pub():raise ValueError('Wrong release key')
    img=source.read_bytes()
    if pub() not in img:raise ValueError('Image does not contain the release public key')
    h=desc(img)
    sig=utils.decode_dss_signature(k.sign(h,ec.ECDSA(hashes.SHA256())))
    data=h+b''.join(i.to_bytes(32,'big') for i in sig)+img
    print('Verified',check(data),len(data),hashlib.sha256(data).hexdigest())
    out.write_bytes(data)
if __name__=='__main__':
    if sys.argv[1]=='init':init(Path(sys.argv[2]))
    elif sys.argv[1]=='sign':sign(*map(Path,sys.argv[2:]))
    elif sys.argv[1]=='verify':print(check(Path(sys.argv[2]).read_bytes()))
    else:raise ValueError('init KEY | sign KEY INPUT OUTPUT | verify PACKAGE')
