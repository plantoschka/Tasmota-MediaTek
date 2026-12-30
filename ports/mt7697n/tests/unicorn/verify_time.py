import struct
import sys
from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_LR, UC_ARM_REG_SP, UC_ARM_REG_PC

cpu=Uc(UC_ARCH_ARM,UC_MODE_THUMB|UC_MODE_MCLASS)
cpu.mem_map(0x10000000,0x400000)
cpu.mem_map(0x20000000,0x40000)
with open(sys.argv[1],"rb") as f:
    elf=ELFFile(f)
    sym={s.name:s["st_value"] & ~1 for s in elf.get_section_by_name(".symtab").iter_symbols()}
    text=elf.get_section_by_name(".text")
    cpu.mem_write(text["sh_addr"],text.data())
record=sym["_ZZN6mt76977latencyEvE4data"]
p=0x20030000
payload=p+128
iface=p+512
seen=[]
def hook(u,pc,size,data):
    if pc==sym["variant_millis"]:
        u.reg_write(UC_ARM_REG_R0,235)
        u.reg_write(UC_ARM_REG_PC,u.reg_read(UC_ARM_REG_LR))
    elif pc==sym["udp_input"]:
        seen.append((u.reg_read(UC_ARM_REG_R0),u.reg_read(UC_ARM_REG_R1)))
        u.emu_stop()
cpu.hook_add(UC_HOOK_CODE,hook)
for state,port,token,size,after in [(0,123,7,56,0),(1,123,7,55,1),(1,53,7,56,1),(1,123,9,56,1),(1,123,7,56,235),(235,123,7,56,235)]:
    udp=bytearray(56)
    udp[1]=port;udp[8]=0x24;udp[39]=token
    cpu.mem_write(record,struct.pack("<I",state)+bytes(7)+b"\x07")
    cpu.mem_write(payload,bytes(udp))
    buf=struct.pack("<IIHH",0,payload,size,size)
    cpu.mem_write(p,buf)
    cpu.reg_write(UC_ARM_REG_SP,0x2003f000)
    cpu.reg_write(UC_ARM_REG_LR,0x10001001)
    cpu.reg_write(UC_ARM_REG_R0,p)
    cpu.reg_write(UC_ARM_REG_R1,iface)
    cpu.emu_start(sym["__wrap_udp_input"]|1,0x10001000,count=3000)
    assert seen==[(p,iface)]
    seen.clear()
    assert cpu.mem_read(payload,56)==udp and cpu.mem_read(p,len(buf))==buf
    assert cpu.mem_read(record,4)==struct.pack("<I",after)
print("ARM UDP timing: matching response, idle, short, unrelated and duplicate packets, unchanged forwarding passed.")
