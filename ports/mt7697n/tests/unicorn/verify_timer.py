"""Run the linked SDK scan scheduler and observe its actual timer arguments."""
from pathlib import Path
exec(Path(__file__).with_name('verify_scan.py').read_text())
from unicorn.arm_const import UC_ARM_REG_R1, UC_ARM_REG_R2
regs=(UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2)
scheduled=[]; associated=[]
def spy(cpu,pc,size,user):
 if pc==s['eloop_register_timeout']:
    scheduled.append(tuple(cpu.reg_read(r) for r in regs[:2]))
 elif pc==s['wpa_supplicant_associate']:
    associated.append(tuple(cpu.reg_read(r) for r in regs))
 elif pc not in (s['wpa_msg'],s['eloop_is_timeout_registered'],s['eloop_cancel_timeout']):return
 cpu.reg_write(UC_ARM_REG_R0,0)
 cpu.reg_write(UC_ARM_REG_PC,cpu.reg_read(UC_ARM_REG_LR))
u.hook_add(UC_HOOK_CODE,spy)
w=0x20031000
def write(addr,v):u.mem_write(addr,struct.pack('<I',v))
write(w+148,w+1024);write(w+1024,w+2048)
def call(fn,b,c):
 for reg,v in zip(regs,(w,b,c)):u.reg_write(reg,v)
 u.reg_write(UC_ARM_REG_SP,0x2003f000)
 u.reg_write(UC_ARM_REG_LR,0x10001001)
 u.emu_start(s['__wrap_wpa_supplicant_'+fn]|1,0x10001000,count=3000)
 assert u.reg_read(UC_ARM_REG_PC)==0x10001000
u.mem_write(h,bytes(32))
tick=336
call('req_scan',0,100000)
write(h,6)
call('req_scan',0,0)
call('req_scan',1,100000)
call('req_scan',0,100000)
call('req_scan',0,100000)
assert scheduled==[(0,100000),(0,0),(1,100000),(0,0),(0,100000)],scheduled
write(h+8,1);write(h+20,440)
tick=443
call('associate',w+4096,w+2048)
assert associated==[(w,w+4096,w+2048)]
assert struct.unpack('<II',u.mem_read(h+24,8))==(336,443)
print('ARM SDK timer and association forwarding passed',scheduled)
