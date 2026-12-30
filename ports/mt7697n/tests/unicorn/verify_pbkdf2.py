"""Verify V13 ARM ELF invariants, TCM placement, stack hygiene, and exact PBKDF2 instruction counts in Unicorn."""
import argparse
import hashlib
import struct
from pathlib import Path
from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_HOOK_CODE
from unicorn.arm_const import (
    UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
    UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC,
)

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("elf", type=Path)
parser.add_argument("ota", type=Path)
parser.add_argument("--expected-hw", required=True)
args = parser.parse_args()

with args.elf.open("rb") as f:
    elf = ELFFile(f)
    symtab = elf.get_section_by_name(".symtab")
    symbols = {s.name: s["st_value"] for s in symtab.iter_symbols()
               if s["st_shndx"] != "SHN_UNDEF"}
    sym_sizes = {s.name: s["st_size"] for s in symtab.iter_symbols()
                 if s["st_shndx"] != "SHN_UNDEF"}
    sections = [(s["sh_addr"], s.data()) for s in elf.iter_sections()
                if s["sh_flags"] & 2 and s["sh_type"] != "SHT_NOBITS"]
    allocated = b"".join(data for _, data in sections)
    ramtext_sec = elf.get_section_by_name(".ramTEXT")
    tcmbss_sec = elf.get_section_by_name(".tcmBSS")
    tcm_used = ramtext_sec["sh_size"] + tcmbss_sec["sh_size"]
    tcm_free = 0x10000 - tcm_used

# 1. Verify expected hardware revision string in ELF and OTA payload.
hw_bytes = args.expected_hw.encode("ascii") + b"\0"
ota_bytes = args.ota.read_bytes()
assert hw_bytes in allocated, f"Missing {args.expected_hw} in ELF"
assert hw_bytes in ota_bytes[156:-20], f"Missing {args.expected_hw} in OTA payload"
if "Ceiling 4" not in args.expected_hw:
    assert b"Ceiling 4 calibration" not in allocated, "Unexpected Ceiling 4 calibration in ELF"
if "Ceiling 3" not in args.expected_hw:
    assert b"Ceiling 3 calibration" not in allocated, "Unexpected Ceiling 3 calibration in ELF"

# 2. Verify V13 hot PBKDF2 functions are linked in 0-wait-state TCMRAM (.ramTEXT)
#    and no persistent PMK cache or BearSSL HMAC is linked.
core_sym = "sha1_compress_20_core"
compress_sym = "mt7697_sha1_compress_20"
rounds_sym = "mt7697_sha1_pbkdf2_rounds"
for name in (core_sym, compress_sym, rounds_sym):
    assert name in symbols, f"Missing in-RAM PBKDF2 symbol: {name}"
    addr = symbols[name] & ~1
    assert 0x00100000 <= addr < 0x00110000, f"{name} not in TCMRAM: {hex(addr)}"
assert tcm_free >= 10240, f"Too little free TCMRAM left: {tcm_free} bytes"
assert "wifi_config_get_pmk" not in symbols and b"wifi_pmk\0" not in allocated
assert "br_hmac_init" not in symbols, "BearSSL hmac should no longer be linked"
print(f"TCMRAM: .ramTEXT={ramtext_sec['sh_size']} B, .tcmBSS={tcmbss_sec['sh_size']} B, free={tcm_free} B "
      f"(core={sym_sizes[core_sym]} B @ {hex(symbols[core_sym] & ~1)}, "
      f"rounds={sym_sizes[rounds_sym]} B @ {hex(symbols[rounds_sym] & ~1)})")

# 3. Execute __wrap_pbkdf2_sha1 in Unicorn across 5 IEEE/edge vectors (V13 + SDK check)
#    and count exact TCM vs Flash-XIP instructions.
cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
for base, size in ((0x10000000, 0x400000), (0x20000000, 0x40000),
                   (0x00100000, 0x10000), (0x830C0000, 0x1000)):
    cpu.mem_map(base, size)
for addr, data in sections:
    cpu.mem_write(addr, data)

variant_millis_addr = symbols["variant_millis"] & ~1
saved_millis_bytes = bytes(cpu.mem_read(variant_millis_addr, 4))
cpu.mem_write(variant_millis_addr, bytes.fromhex("19207047"))  # movs r0, #25; bx lr
flag = symbols["_ZZN6mt769711wifiBootKeyEvE3key"] & ~1
sp = 0x2003e000

fixtures = (
    (b"password", b"IEEE"),
    (b"ThisIsAPassword", b"ThisIsASSID"),
    (b"a" * 32, b"Z" * 32),
    (b"12345678", b"X"),
    (b"x" * 63, b"T" * 32),
)

# First run all 5 fixtures fast (without per-instruction Python hook) to verify exact outputs & stack bounds.
for password, network in fixtures:
    expected = hashlib.pbkdf2_hmac("sha1", password, network, 4096, 32)
    cpu.mem_write(flag, struct.pack("<III", 1, 0, 0))
    cpu.mem_write(0x20030000, password + b"\0")
    cpu.mem_write(0x20030100, network + b"\0")
    cpu.mem_write(0x200301ff, b"!" * 34)
    cpu.mem_write(sp - 2048, b"Z" * 2048)
    cpu.mem_write(sp, struct.pack("<II", 0x20030200, 32))
    for reg, val in ((UC_ARM_REG_R0, 0x20030000), (UC_ARM_REG_R1, 0x20030100),
                     (UC_ARM_REG_R2, len(network)), (UC_ARM_REG_R3, 4096),
                     (UC_ARM_REG_SP, sp), (UC_ARM_REG_LR, 0x10001001)):
        cpu.reg_write(reg, val)
    cpu.emu_start(symbols["__wrap_pbkdf2_sha1"] | 1, 0x10001000, timeout=15000000)
    assert cpu.reg_read(UC_ARM_REG_PC) == 0x10001000 and cpu.reg_read(UC_ARM_REG_R0) == 0
    assert cpu.mem_read(0x200301ff, 34) == b"!" + expected + b"!"
    assert cpu.mem_read(flag, 12) == struct.pack("<III", 0, 25, 25)
    # Stack consumption must remain well under 1024 bytes.
    assert cpu.mem_read(sp - 2048, 1024) == b"Z" * 1024
    # Work destructor must wipe password and derived PMK from stack frame.
    stack_used = bytes(cpu.mem_read(sp - 1024, 1024))
    assert password not in stack_used and expected not in stack_used

# Now measure exact instruction count (TCM vs Flash-XIP) on a fresh Uc instance
# (Unicorn caches JIT blocks compiled prior to hook_add).
cpu_count = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
for base, size in ((0x10000000, 0x400000), (0x20000000, 0x40000), (0x00100000, 0x10000)):
    cpu_count.mem_map(base, size)
for addr, data in sections:
    cpu_count.mem_write(addr, data)
cpu_count.mem_write(variant_millis_addr, bytes.fromhex("19207047"))

counts = [0, 0]  # [flash_xip, tcm_ram]
def count_hook(uc, addr, sz, data):
    if addr < 0x10000000:
        counts[1] += 1
    else:
        counts[0] += 1

cpu_count.hook_add(UC_HOOK_CODE, count_hook)
password, network = b"MyPassword1234", b"MyWifiSSID"
expected = hashlib.pbkdf2_hmac("sha1", password, network, 4096, 32)
cpu_count.mem_write(flag, struct.pack("<III", 1, 0, 0))
cpu_count.mem_write(0x20030000, password + b"\0")
cpu_count.mem_write(0x20030100, network + b"\0")
cpu_count.mem_write(sp, struct.pack("<II", 0x20030200, 32))
for reg, val in ((UC_ARM_REG_R0, 0x20030000), (UC_ARM_REG_R1, 0x20030100),
                 (UC_ARM_REG_R2, len(network)), (UC_ARM_REG_R3, 4096),
                 (UC_ARM_REG_SP, sp), (UC_ARM_REG_LR, 0x10001001)):
    cpu_count.reg_write(reg, val)
cpu_count.emu_start(symbols["__wrap_pbkdf2_sha1"] | 1, 0x10001000)
assert cpu_count.reg_read(UC_ARM_REG_PC) == 0x10001000 and cpu_count.reg_read(UC_ARM_REG_R0) == 0
assert cpu_count.mem_read(0x20030200, 32) == expected
cpu.mem_write(variant_millis_addr, saved_millis_bytes)

total_insns = counts[0] + counts[1]
tcm_pct = 100.0 * counts[1] / total_insns
assert tcm_pct > 99.8, f"Expected >99.8% TCM execution, got {tcm_pct:.2f}%"
assert total_insns < 17_000_000, f"Instruction count too high: {total_insns:,}"
est_ms_conservative = total_insns * 7.72e-6
est_ms_m4_pipelined = total_insns * 1.10 / 192e3
print(f"V13 PBKDF2 benchmark: total={total_insns:,} insns (tcm_ram={counts[1]:,} [{tcm_pct:.3f}%], "
      f"flash_xip={counts[0]:,}) | ~{est_ms_m4_pipelined:.1f} ms M4-pipelined / ~{est_ms_conservative:.1f} ms @ 7.72 ns/insn "
      f"(vs V12 49,128,987 insns / 379 ms = {49128987 / total_insns:.2f}x fewer insns)")

# 4. Verify Clock::begin() non-blocking RTC probe and NativeNtpRetryDelay().
begin_sym = next((k for k in symbols if "ylxd01yl" in k and "Clock" in k and "begin" in k), None)
assert begin_sym is not None
millis_addr = symbols["millis"] & ~1
hal_rtc_init_addr = symbols["hal_rtc_init"] & ~1
hal_rtc_unlock_addr = symbols["halRTCUnlock"] & ~1
rtc_init_hit = False
insn_count = 0

def rtc_hook(uc, address, size, data):
    global rtc_init_hit, insn_count
    insn_count += 1
    if address in (hal_rtc_init_addr, hal_rtc_unlock_addr):
        rtc_init_hit = True
        uc.emu_stop()
    elif address == millis_addr:
        uc.reg_write(UC_ARM_REG_R0, 123)
        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

cpu.hook_add(UC_HOOK_CODE, rtc_hook)
clock_buf = 0x2003E000
for bits, trust in ((0, 0), (0, 1), (2, 0), (2, 1)):
    cpu.mem_write(0x830C0100, bits.to_bytes(4, "little"))
    rtc_init_hit = False
    insn_count = 0
    cpu.mem_write(clock_buf, bytes(96))
    cpu.reg_write(UC_ARM_REG_SP, 0x2003F000)
    cpu.reg_write(UC_ARM_REG_LR, 0x10001001)
    cpu.reg_write(UC_ARM_REG_R0, clock_buf)
    cpu.reg_write(UC_ARM_REG_R1, trust)
    cpu.emu_start(symbols[begin_sym] | 1, 0x10001000, count=2000)
    assert rtc_init_hit == bool(bits and trust)
    assert insn_count < 200

rtc_addr = symbols["Rtc"]
cpu.mem_write(rtc_addr, (42).to_bytes(4, "little"))
cpu.reg_write(UC_ARM_REG_SP, 0x2003F000)
cpu.reg_write(UC_ARM_REG_LR, 0x10001001)
cpu.emu_start(symbols["_Z19NativeNtpRetryDelayv"] | 1, 0x10001000, count=500)
assert cpu.reg_read(UC_ARM_REG_PC) == 0x10001000 and cpu.reg_read(UC_ARM_REG_R0) == 2000

cpu.mem_write(rtc_addr, (1700000000).to_bytes(4, "little"))
cpu.reg_write(UC_ARM_REG_SP, 0x2003F000)
cpu.reg_write(UC_ARM_REG_LR, 0x10001001)
cpu.emu_start(symbols["_Z19NativeNtpRetryDelayv"] | 1, 0x10001000, count=500)
assert cpu.reg_read(UC_ARM_REG_PC) == 0x10001000 and cpu.reg_read(UC_ARM_REG_R0) == 60000

print(f"ARM v13 check passed ({args.expected_hw}): 5 PBKDF2 fixtures + stack wipe + TCM placement + RTC probe + NTP backoff verified")
