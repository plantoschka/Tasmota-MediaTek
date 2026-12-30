"""Run V8 timing wrappers in Unicorn with stubbed radio and TCP/IP calls."""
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
record=sym["_ZZN6mt76979bootTimesEvE6record"]
ticks=iter(range(100,108))
calls=[]
def stub(u,pc,size,data):
    if pc==sym["variant_millis"]:
        u.reg_write(UC_ARM_REG_R0,next(ticks))
    elif pc==sym["connsys_util_firmware_download"]:
        calls.append("radio")
        u.reg_write(UC_ARM_REG_R0,0xfffffffd)
    elif pc==sym["lwip_tcpip_init"]:
        calls.append("tcp")
        assert u.reg_read(UC_ARM_REG_R0)==0x20012000 and u.reg_read(UC_ARM_REG_R1)==3
    else:
        return
    u.reg_write(UC_ARM_REG_PC,u.reg_read(UC_ARM_REG_LR))
cpu.hook_add(UC_HOOK_CODE,stub)
def run(name):
    for reg,val in [(UC_ARM_REG_R0,0x20012000),(UC_ARM_REG_R1,3),(UC_ARM_REG_SP,0x2003f000),(UC_ARM_REG_LR,0x10001001)]:
        cpu.reg_write(reg,val)
    cpu.emu_start(sym["__wrap_"+name]|1,0x10001000,count=150)
    assert cpu.reg_read(UC_ARM_REG_PC)==0x10001000
    return cpu.reg_read(UC_ARM_REG_R0)
for i in range(2):
    assert run("connsys_util_firmware_download")==0xfffffffd
    run("lwip_tcpip_init")
    assert struct.unpack("<2I",cpu.mem_read(record+52,8))==(100,101)
    assert struct.unpack("<2I",cpu.mem_read(record+64,8))==(102,103)
assert calls==["radio","tcp"]*2
print("V8 ARM timestamps, first observation retention, return code and argument forwarding passed.")
