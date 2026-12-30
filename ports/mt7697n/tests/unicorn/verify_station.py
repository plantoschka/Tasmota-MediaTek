"""Interoperability check against SDK and Python using only fixed synthetic WLAN fixtures."""
import struct,sys,hashlib
from elftools.elf.elffile import ELFFile
from unicorn import Uc,UC_ARCH_ARM,UC_MODE_THUMB,UC_MODE_MCLASS
from unicorn.arm_const import UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3,UC_ARM_REG_SP,UC_ARM_REG_PC,UC_ARM_REG_LR
cpu=Uc(UC_ARCH_ARM,UC_MODE_THUMB|UC_MODE_MCLASS)
for addr,size in ((0x10000000,0x400000),(0x20000000,0x40000),(0x100000,0x10000)):
    cpu.mem_map(addr,size)
with open(sys.argv[1],"rb") as f:
    elf=ELFFile(f)
    sym={s.name:s["st_value"] & ~1 for s in elf.get_section_by_name(".symtab").iter_symbols()}
    for sec in elf.iter_sections():
        if sec["sh_flags"] & 2 and sec["sh_type"]!="SHT_NOBITS":cpu.mem_write(sec["sh_addr"],sec.data())
cpu.mem_write(sym["variant_millis"],bytes.fromhex("19207047")) # synthetic 25 ms tick
flag=sym["_ZZN6mt769711wifiBootKeyEvE3key"]
sp=0x2003e000
for password,network in ((b"password",b"IEEE"),(b"x"*63,b"T"*32),(b"test wifi 123",b"test-room")):
    expected=hashlib.pbkdf2_hmac("sha1",password,network,4096,32)
    for armed in (1,0):
        cpu.mem_write(flag,struct.pack("<III",armed,0,0))
        cpu.mem_write(0x20030000,password+b"\0")
        cpu.mem_write(0x20030100,network+b"\0")
        cpu.mem_write(0x200301ff,b"!"*34)
        cpu.mem_write(sp-4096,b"Z"*4096)
        cpu.mem_write(sp,struct.pack("<II",0x20030200,32))
        for reg,val in [(UC_ARM_REG_R0,0x20030000),(UC_ARM_REG_R1,0x20030100),(UC_ARM_REG_R2,len(network)),(UC_ARM_REG_R3,4096),(UC_ARM_REG_SP,sp),(UC_ARM_REG_LR,0x10001001)]:
            cpu.reg_write(reg,val)
        cpu.emu_start(sym["__wrap_pbkdf2_sha1"]|1,0x10001000,timeout=15000000)
        assert cpu.reg_read(UC_ARM_REG_PC)==0x10001000 and cpu.reg_read(UC_ARM_REG_R0)==0
        assert cpu.mem_read(0x200301ff,34)==b"!"+expected+b"!"
        assert cpu.mem_read(flag,12)==struct.pack("<III",0,25*armed,25*armed)
        assert cpu.mem_read(sp-4096,2048)==b"Z"*2048
        print("ARM fixture passed",len(password),len(network),"V11" if armed else "SDK")
