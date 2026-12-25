"""Record every peripheral write the GP-150 app makes from boot to the home screen, in emulation (docs/gp150/port_notes.md).

    .local/venv/bin/python tools/gp150/trace_boot.py FW.bin OUT.pkl [--adc2]

The app (V1.1.1) probes for its input converter at I2C 0x10 and, with no answer, takes the one at 0x13: --adc2 traces
that second board variant. OUT.pkl holds the list of (address, size, value, pc) in order. Nothing touches the pedal.
"""
import pickle
import struct
import sys

from unicorn import UC_HOOK_CODE, UC_MEM_WRITE         # noqa: E402
from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_R0   # noqa: E402
from core.project import GP150                         # noqa: E402
from core.uiemu import UiEmu                           # noqa: E402


GPIO3, SDA = 0x401c0000, 1 << 5                         # codec I2C data line
PROBE_RESULT = 0x4822                                   # after the probe of 0x10: r0 = 0 when it answered
LPSPI4_SR = 0x403a0014                                  # the display bus: TX FIFO ready and transfer done, or
SPI_IDLE = 1 << 0 | 1 << 10                             # the app's driver gives up after the first byte


class Tracer(UiEmu):
    def __init__(self, project):
        self.writes = []
        super().__init__(project)

    def _mmio(self, uc, access, addr, size, value, ud):
        if access == UC_MEM_WRITE and addr < 0x50000000:
            self.writes.append((addr, size, value & 0xffffffff, uc.reg_read(UC_ARM_REG_PC)))
        super()._mmio(uc, access, addr, size, value, ud)
        if access != UC_MEM_WRITE and addr == LPSPI4_SR:
            uc.mem_write(addr, struct.pack('<I', SPI_IDLE))
        if access != UC_MEM_WRITE and addr == GPIO3 and not self.regs.get(GPIO3 + 4, 0) & SDA:
            # the codec bus driver reads the ACK from DR with SDA released: answer ACK, or it stops after that byte
            uc.mem_write(addr, struct.pack('<I', self.regs.get(GPIO3, 0) & ~SDA))


if __name__ == '__main__':
    emu = Tracer(GP150.open(sys.argv[1]))
    if '--adc2' in sys.argv:
        emu.uc.hook_add(UC_HOOK_CODE, lambda uc, *a: uc.reg_write(UC_ARM_REG_R0, 0xffffffff),
                        begin=PROBE_RESULT, end=PROBE_RESULT)
    emu.run_to(1, 1500, 600)
    with open(sys.argv[2], 'wb') as f:
        pickle.dump(emu.writes, f)
    print('%d peripheral writes up to the home screen' % len(emu.writes))
