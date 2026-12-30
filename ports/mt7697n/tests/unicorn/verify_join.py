"""Linked V17 instrumentation, no hardware or real credentials."""
import sys,struct
from elftools.elf.elffile import ELFFile
from unicorn import Uc,UC_ARCH_ARM,UC_MODE_THUMB,UC_MODE_MCLASS,UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3,UC_ARM_REG_SP,UC_ARM_REG_PC,UC_ARM_REG_LR
u=Uc(UC_ARCH_ARM,UC_MODE_THUMB|UC_MODE_MCLASS)
for a,n in [(0x10000000,0x400000),(0x20000000,0x40000),(0x100000,65536)]:u.mem_map(a,n)
with open(sys.argv[1],"rb") as f:
 e=ELFFile(f)
 s={x.name:x['st_value']&~1 for x in e.get_section_by_name('.symtab').iter_symbols()}
 for sec in e.iter_sections():
    if sec['sh_flags']&2 and sec['sh_type']!='SHT_NOBITS':u.mem_write(sec['sh_addr'],sec.data())
regs=[UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3]
def call(fn,*args):
 for r,v in zip(regs,args):u.reg_write(r,v)
 u.reg_write(UC_ARM_REG_SP,0x2003f000)
 u.reg_write(UC_ARM_REG_LR,0x10001001)
 u.emu_start((fn if isinstance(fn,int) else s[fn])|1,0x10001000,count=3000)
 assert u.reg_read(UC_ARM_REG_PC)==0x10001000
 return u.reg_read(UC_ARM_REG_R0)
words=lambda p,n=1:struct.unpack('<'+'I'*n,u.mem_read(p,4*n))
trace=s['_ZZN6mt769710joinTimingEvE4data']
iface=0x20030000;p=iface+512;payload=p+128;tx=0x10002000
calls=[]
stubs={s[name]:count for name,count in [('wpa_supplicant_set_state',2),('wifi_os_task_sleep',1),('wpa_sm_rx_eapol',4),('ethernet_input',2)]}
stubs[tx]=2
def hook(cpu,pc,size,user):
 global now
 if pc==s['variant_millis']:value=now
 elif pc in stubs:
    args=tuple(cpu.reg_read(r) for r in regs[:stubs[pc]])
    calls.append((pc,args))
    if pc==s['wifi_os_task_sleep']:now+=args[0]
    value=txret if pc==tx else 7
 else:return
 cpu.reg_write(UC_ARM_REG_R0,value)
 cpu.reg_write(UC_ARM_REG_PC,cpu.reg_read(UC_ARM_REG_LR))
u.hook_add(UC_HOOK_CODE,hook)
def forward(name,*args):
 calls.clear()
 ret=call('__wrap_'+name,*args)
 assert calls==[(s[name],args)]
 return ret
now=455;forward('wpa_supplicant_set_state',p,6)
now=500;assert forward('wpa_sm_rx_eapol',p,1234,5678,42)==7
now=600;forward('wpa_sm_rx_eapol',p,2345,6789,56)
now=651;forward('wpa_supplicant_set_state',p,9)
now=652;forward('wifi_os_task_sleep',30)
assert words(trace,5)==(455,500,651,652,682)
ip=bytes([192,0,2,2]);gw=bytes([192,0,2,1])
u.mem_write(iface+4,ip);u.mem_write(iface+12,gw);u.mem_write(iface+24,struct.pack('<I',tx|1))
call('_ZN6mt769712watchGatewayEP5netif',iface)
out=words(iface+24)[0];assert out!=tx|1
def frame(code,src,dst):
 raw=bytes(12)+bytes.fromhex('080600010800060400')+bytes([code])+bytes(6)+src+bytes(6)+dst
 u.mem_write(payload,raw)
 u.mem_write(p,struct.pack('<IIHH',0,payload,len(raw),len(raw)))
 return raw
for target,txret,stamp in [(ip,0,0),(gw,1,0),(gw,0,701)]:
 now=701;raw=frame(1,ip,target);calls.clear()
 assert call(out,iface,p)==txret and calls==[(tx,(iface,p))]
 assert words(trace+20)[0]==stamp and u.mem_read(payload,len(raw))==raw
assert words(iface+24)[0]==tx|1
for source,stamp in [(ip,0),(gw,707)]:
 now=707;raw=frame(2,source,ip)
 assert forward('ethernet_input',p,iface)==7 and words(trace+24)[0]==stamp
 assert u.mem_read(payload,len(raw))==raw
assert words(trace,7)==(455,500,651,652,682,701,707)
print('PASS first events, EAPOL forwarding, sleep(30), gateway ARP request/reply, failed TX, unrelated ARP, callback restoration and unmodified buffers')
