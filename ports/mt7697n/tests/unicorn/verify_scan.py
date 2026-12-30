"""Verify the linked scan instrumentation forwards SDK results unchanged."""
import sys,struct
from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_R0,UC_ARM_REG_SP,UC_ARM_REG_LR,UC_ARM_REG_PC
u=Uc(UC_ARCH_ARM,UC_MODE_THUMB|UC_MODE_MCLASS)
for a,n in [(0x10000000,0x400000),(0x20000000,0x40000),(0x100000,65536)]:u.mem_map(a,n)
with open(sys.argv[1],'rb') as f:
 e=ELFFile(f)
 s={x.name:x['st_value']&~1 for x in e.get_section_by_name('.symtab').iter_symbols()}
 for sec in e.iter_sections():
    if sec['sh_flags']&2 and sec['sh_type']!='SHT_NOBITS':u.mem_write(sec['sh_addr'],sec.data())
req='wifi_get_scan_param_and_channel_list'
tab='wifi_scan_table_array'
calls=[]
def stub(cpu,pc,size,user):
 if pc==s['variant_millis']:value=tick
 elif pc==s[req]:
    assert cpu.reg_read(UC_ARM_REG_R0)==0x20030100
    calls.append(req);value=0x20030200
 elif pc==s[tab]:calls.append(tab);value=0x20030300
 else:return
 cpu.reg_write(UC_ARM_REG_R0,value)
 cpu.reg_write(UC_ARM_REG_PC,cpu.reg_read(UC_ARM_REG_LR))
u.hook_add(UC_HOOK_CODE,stub)
def run(fn):
 u.reg_write(UC_ARM_REG_SP,0x2003f000)
 u.reg_write(UC_ARM_REG_LR,0x10001001)
 u.reg_write(UC_ARM_REG_R0,0x20030100)
 u.emu_start(s['__wrap_'+fn]|1,0x10001000,count=3000)
 assert u.reg_read(UC_ARM_REG_PC)==0x10001000
 assert u.reg_read(UC_ARM_REG_R0)==(0x20030200 if fn==req else 0x20030300)
h=s['_ZZN6mt76978scanHintEvE1h']
for tick,fn in [(100,tab),(350,req),(440,tab),(500,tab),(900,req),(999,tab)]:run(fn)
assert calls==[tab,req,tab,tab,req,tab]
assert struct.unpack('<II',u.mem_read(h+16,8))==(350,440)
print('ARM scan hooks passed: SDK calls, pointers, first timestamps, duplicates and retry.')
