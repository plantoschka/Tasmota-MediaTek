"""Simulate both SDK station command paths. Only synthetic arguments."""
from pathlib import Path
exec(Path(__file__).with_name('verify_join.py').read_text())
for name,count in [('wpa_supplicant_associate',3),('wpa_supplicant_event',3),
                   ('wifi_inband_bssid',4),('wifi_inband_ssid_channel',4)]:
 stubs[s[name]]=count
# Count stack arguments before the stub returns to the caller.
def timed(fn,args,extras):
 global now
 for r,v in zip(regs,args):u.reg_write(r,v)
 sp=0x2003c000
 u.mem_write(sp,struct.pack('<II',*extras))
 u.reg_write(UC_ARM_REG_SP,sp)
 u.reg_write(UC_ARM_REG_LR,0x10001001)
 u.emu_start(s['__wrap_'+fn]|1,s[fn],count=2000)
 assert u.reg_read(UC_ARM_REG_PC)==s[fn]
 assert tuple(u.reg_read(r) for r in regs)==args
 a=u.reg_read(UC_ARM_REG_SP)
 n=2 if fn=='wifi_inband_bssid' else 1
 assert words(a,n)==extras[:n]
 now+=7
 u.reg_write(UC_ARM_REG_R0,0xfffffffb)
 u.emu_start(u.reg_read(UC_ARM_REG_LR)|1,0x10001000,count=2000)
 assert u.reg_read(UC_ARM_REG_PC)==0x10001000 and u.reg_read(UC_ARM_REG_R0)==0xfffffffb
 assert u.reg_read(UC_ARM_REG_SP)==sp
for kind,fn,args,extra in [(1,'wifi_inband_bssid',(1,p,6,0),(4,p+40)),
                           (2,'wifi_inband_ssid_channel',(1,0,p,p+40),(6,0))]:
 u.mem_write(trace,bytes(56))
 now=400
 timed(fn,args,extra)
 assert not any(words(trace+28,7))
 now=431
 u.reg_write(UC_ARM_REG_SP,0x2003f000)
 u.reg_write(UC_ARM_REG_LR,0x10001001)
 for r,v in zip(regs,(p,p+16,p+32)):u.reg_write(r,v)
 u.emu_start(s['__wrap_wpa_supplicant_associate']|1,s['wpa_supplicant_associate'],count=2000)
 assert u.reg_read(UC_ARM_REG_PC)==s['wpa_supplicant_associate']
 assert tuple(u.reg_read(r) for r in regs[:3])==(p,p+16,p+32)
 saved=u.context_save()
 now=441
 timed(fn,args,extra)
 u.context_restore(saved)
 now=450
 u.emu_start(u.reg_read(UC_ARM_REG_LR)|1,0x10001000,count=2000)
 assert u.reg_read(UC_ARM_REG_PC)==0x10001000
 now=600;forward('wpa_supplicant_event',p,3,p+16)
 now=671;forward('wpa_supplicant_event',p,0,p+16)
 now=990;forward('wpa_supplicant_event',p,0,p+16)
 assert words(trace+28,7)==(431,441,448,450,671,kind,6),words(trace+28,7)
print('PASS: both association paths, register and stack arguments, error return, unrelated events and earliest timestamps.')
