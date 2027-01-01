"""Build only the REF loader. No connection to the board, no signing step."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import argparse
import os
import re
import shutil
import struct
import subprocess

HERE = Path(__file__).resolve().parent
COMMON = [
    "-DuECC_PLATFORM=0", "-DuECC_WORD_SIZE=4", "-DuECC_SUPPORT_COMPRESSED_POINT=0",
    "-DuECC_SUPPORTS_secp160r1=0", "-DuECC_SUPPORTS_secp192r1=0",
    "-DuECC_SUPPORTS_secp224r1=0", "-DuECC_SUPPORTS_secp256k1=0",
    "-DuECC_SUPPORTS_secp256r1=1",
]
VERIFY = [
    "src/trust.c", "src/journal.c", "src/state.c", "vendor/micro-ecc/uECC.c",
    "vendor/tinycrypt/sha256.c", "vendor/tinycrypt/utils.c"
]
INCLUDE = ["include", "vendor/micro-ecc", "vendor/tinycrypt/include"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--toolchain", type=Path, default=os.getenv("ARM_GCC_BIN"),
                        help="Directory containing arm-none-eabi-gcc")
    parser.add_argument("--output", type=Path, default=HERE / "build")
    parser.add_argument("-j", type=int, default=min(os.cpu_count() or 1, 6))
    args = parser.parse_args()
    tc = args.toolchain
    if tc is None and not shutil.which("arm-none-eabi-gcc"):
        tc = HERE.parents[1] / "zg-build/pio/packages/toolchain-gccarmnoneeabi/bin"
    env = os.environ.copy()
    if tc:
        env["PATH"] = str(tc.resolve()) + os.pathsep + env["PATH"]
    out = args.output.resolve()
    out.mkdir(exist_ok=True, parents=True)
    path = os.path.relpath(out, HERE) if HERE.drive == out.drive else str(out)
    def run(cmd,*arguments):
        binary = shutil.which("arm-none-eabi-" + cmd, path=env["PATH"])
        if not binary:
            raise SystemExit("Need Arm GNU Toolchain. Use --toolchain <bin>.")
        subprocess.run([binary,*arguments], cwd=HERE, check=True, env=env)
    fw = "../firmware/"
    hal = fw+"Drivers/STM32F4xx_HAL_Driver/"
    usb = fw+"Middlewares/ST/STM32_USB_Device_Library/Core/"
    includes = INCLUDE+[fw+"Core/Inc",fw+"USB_DEVICE/Target",usb+"Inc",
        hal+"Inc",hal+"Inc/Legacy",fw+"Drivers/CMSIS/Include",
        fw+"Drivers/CMSIS/Device/ST/STM32F4xx/Include"]
    src = VERIFY+["src/usb.c","src/platform.c",fw+"startup/startup_stm32f405xx.s",
                  fw+"Core/Src/system_stm32f4xx.c","src/pcd.c"]
    src += [usb+"Src/usbd_"+m+".c" for m in ["core","ctlreq","ioreq"]]
    src += [hal+"Src/stm32f4xx_"+m+".c" for m in
            ["hal","hal_cortex","hal_flash","hal_flash_ex","hal_rcc","hal_rcc_ex",
             "hal_gpio","hal_pcd","hal_pcd_ex","ll_usb"]]
    cpu = ["-mcpu=cortex-m4","-mthumb","-mfpu=fpv4-sp-d16","-mfloat-abi=hard"]
    specs = ["--specs=nano.specs","--specs=nosys.specs"]
    flags = ["-std=gnu11","-ffunction-sections","-fdata-sections","-fno-common",
             "-Os","-Wall","-Wextra","-DUSE_HAL_DRIVER","-DSTM32F405xx",
             "-DHSE_VALUE=8000000U","-DREF_SLOT_BASE=0x08000000U",
             "-Wno-unused-parameter","-Werror=implicit-function-declaration",
             *COMMON,*["-I"+str(p) for p in includes]]
    def compile_one(file):
        obj = str(Path(path)/(Path(file).name+".o"))
        options = flags if file.endswith(".c") else []
        own = ["-Werror"] if file.startswith("src/") else []
        run("gcc", *cpu, *specs, *options, *own, "-c", file, "-o", obj)
        return obj
    with ThreadPoolExecutor(max_workers=max(1,args.j)) as pool:
        objs = list(pool.map(compile_one,src))
    name = str(Path(path)/"ref-boot")
    run("gcc", *cpu, *specs, "-Tboot.ld", "-Wl,--gc-sections,-Map="+name+".map",
        *objs,"-o",name+".elf")
    run("size",name+".elf")
    run("objcopy","-O","binary",name+".elf",name+".bin")
    blob = (out/"ref-boot.bin").read_bytes()
    sp, pc = struct.unpack_from("<II",blob)
    key = (HERE/"include/release_key.h").read_text(encoding="utf8").split("{")[1].split("}")[0]
    pub = bytes(int(x,16) for x in re.findall(r"0x([0-9a-fA-F]{2})",key))
    if len(blob)>49152 or not (sp==0x20020000 and pc&1 and 0x08000188<=pc<0x08000000+len(blob)):
        raise SystemExit("Loader size or vector check failed")
    if len(pub)!=64 or blob.count(pub)!=1:
        raise SystemExit("Release public key missing in loader")
    for irq in (15,16+52,16+67):
        handler = struct.unpack_from("<I",blob,irq*4)[0]
        if not handler&1 or not 0x20000200<=handler<0x20020000:
            raise SystemExit("Handler is not in SRAM")
    print(f"Boot size {len(blob)}/49152 bytes, reset 0x{pc:08X}, key and RAM vectors OK")
    print(out/"ref-boot.bin")


if __name__=="__main__":
    main()
