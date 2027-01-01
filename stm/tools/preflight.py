"""Read-only REF 1.0.0 migration check. Never opens a probe or serial port."""
from pathlib import Path
import hashlib, argparse, sys
from ref_package import read_small, require, factory, FACTORY_LEN

FULL=1024*1024
OLD_SIZE=340392
OLD='d757f546fa3a52c8422f104717e8a0e6bea343ca50d0552bfc644129f6e6341d'
INITIAL='0abce15d9ce2fcd7e89da6c2a004db729735e2bfce6467036c468f6ba7577218'
def sha(data):return hashlib.sha256(data).hexdigest()
def full(p):
    b=read_small(p,FULL)
    require(len(b)==FULL,'必须读取从 0x08000000 开始的完整 1 MiB 主控 Flash')
    return b
def check(a,b,initial,package,after=None):
    require(len(a)==len(b)==FULL and a==b,"两次整片备份不同或长度错误，请停止迁移")
    require(sha(a[:OLD_SIZE])==OLD,"原机代码与已核对的旧主控文件不同，请保留备份并重新核对机型、方向和参数")
    require(sha(initial)==INITIAL,"与本批次 ST-Link 初装包不符")
    require(factory(initial[:27316],package)==initial,"引导、签名、日志或应用与本次初装布局不符")
    if after is not None:
        require(len(after)==FULL and after[:FACTORY_LEN]==initial,"S0–7 回读不符，请保持动力隔离")
        require(after[FACTORY_LEN:]==a[FACTORY_LEN:],"S8–11 与迁移前不同，请保留所有读回并停止操作")
def main():
    p=argparse.ArgumentParser(description="只在本地比较两个完整 Flash 文件和本批次 REF 首刷包")
    p.add_argument('release',type=Path,help='含 REF-STLink 与 REF-Dual-1.0.0.bin 的目录')
    p.add_argument('backup1',type=Path)
    p.add_argument('backup2',type=Path)
    p.add_argument('--readback',type=Path,help="首次烧录完成、尚未进行任何升级时的整片回读")
    q=p.parse_args()
    require(not q.backup1.samefile(q.backup2),"请分别读取并保存两次备份")
    a,b=full(q.backup1),full(q.backup2)
    print("备份 1 SHA256",sha(a))
    print("备份 2 SHA256",sha(b))
    initial=read_small(q.release/'REF-STLink-1.0.0-08000000.bin')
    pkg=read_small(q.release/'REF-Dual-1.0.0.bin')
    check(a,b,initial,pkg,full(q.readback) if q.readback else None)
    print("两个备份及旧主控版本匹配，初装包校验通过。")
    if q.readback:print("初装回读匹配，S8–11 保持不变。")
    print("本工具不检查板号、选项字节、电气条件、装配、基准和实际方向。")
if __name__=='__main__':
    try:main()
    except (OSError, ValueError, ImportError) as e:
        print("未通过。",e,file=sys.stderr)
        sys.exit(1)
