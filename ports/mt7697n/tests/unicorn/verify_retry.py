"""Simulate an empty first scan, retaining the linked no-candidate scheduler."""
from pathlib import Path
exec(Path(__file__).with_name('verify_timer.py').read_text())
from unicorn.arm_const import UC_ARM_REG_R4
def fixture(cpu,pc,size,user):
 if pc==s['wifi_config_get_scan_channel_number']: val=channels
 elif pc==s['wpa_supplicant_enabled_networks']: val=1
 elif pc==s['wpa_supplicant_get_scan_results']:
    assert tuple(cpu.reg_read(r) for r in regs)==(w,w+1024,1)
    val=reply
 else:return
 cpu.reg_write(UC_ARM_REG_R0,val)
 cpu.reg_write(UC_ARM_REG_PC,cpu.reg_read(UC_ARM_REG_LR))
u.hook_add(UC_HOOK_CODE,fixture)
start=s['_wpa_supplicant_event_scan_results']
word=lambda a:struct.unpack('<I',u.mem_read(a,4))[0]
assert bytes(u.mem_read(start+0x40a,2))==bytes.fromhex('744e')
pointer=word(start+0x5dc)
assert 0x20000000 <= pointer < 0x20040000
lst=0x20030200
orig=bytes(44)+bytes([2,0,1,11,0,0,12,2,1,7])
def scan():
 u.mem_write(lst,orig);write(0x20030100,len(orig));run(req)
for channels,valid,delay,expected in [(13,True,2,100),(1,True,2,100),(13,False,2,1000),(13,True,60,1000)]:
 u.mem_write(h,bytes(96));write(h,6);write(h+72,1)
 tick=335;call('req_scan',0,100000)
 tick=369;scan()
 assert word(h+40)==1 and word(0x20030100)==50
 tick=447;run(tab)
 reply=w+8192 if valid else 0
 call('get_scan_results',w+1024,1)
 assert u.reg_read(UC_ARM_REG_R0)==reply and word(h+32)==(1 if valid else 0xffffffff)
 tick+=delay
 scheduled.clear()
 write(pointer,w+4096);write(w+4096+128,0);write(w+384,0)
 u.reg_write(UC_ARM_REG_R4,w)
 u.reg_write(UC_ARM_REG_SP,0x2003f000)
 if valid:
    u.emu_start((start+0x40a)|1,start+0x4b6,count=4000)
    assert u.reg_read(UC_ARM_REG_PC)==start+0x4b6
 else:call('req_scan',1,0)
 assert scheduled==[(expected//1000,(expected%1000)*1000)],scheduled
 assert word(h+52)==(100 if channels==1 else 1000) and word(h+56)==expected
 tick+=expected;scan()
 if expected==100:
    assert word(h+44)==1 and word(0x20030100)==50 and u.mem_read(lst+46,2)==bytes([6,1])
 else:
    assert word(h+44)==13 and bytes(u.mem_read(lst,len(orig)))==orig
 tick+=76;run(tab);reply=w+8192;write(reply+4,3)
 if expected==100 and channels==13:
    write(reply+4,0)
    call('get_scan_results',w+1024,1)
    tick+=2;scheduled.clear()
    u.reg_write(UC_ARM_REG_R4,w)
    u.reg_write(UC_ARM_REG_SP,0x2003f000)
    u.emu_start((start+0x40a)|1,start+0x4b6,count=4000)
    assert u.reg_read(UC_ARM_REG_PC)==start+0x4b6
    assert scheduled==[(0,100000)],scheduled
    tick+=114;scan()
    assert word(h+84)==13 and word(h+88)==tick and bytes(u.mem_read(lst,len(orig)))==orig
    tick+=800;run(tab)
    assert word(h+92)==tick
    call('req_scan',1,0);assert scheduled[-1]==(1,0)
    print("PASS two short misses, linked SDK scheduler, full third scan and normal subsequent backoff")
    continue
 call('get_scan_results',w+1024,1)
 assert word(h+36)==4
 write(reply+4,0)
 tick+=2;call('associate',w+4096,w+2048)
 assert word(h+68)==tick
 call('req_scan',1,0);assert scheduled[-1]==(1,0)
 print('PASS channels',channels,'valid',valid,'processing ms',delay,'retry ms',expected,'subsequent backoff preserved')
