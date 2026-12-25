"""Run the minimal waveod GP-150 image in emulation, started as the bootloader starts it, and check it.

    .local/venv/bin/python tools/gp150/emu_waveod.py IMAGE.bin ELF TRACE.pkl TRACE_ADC2.pkl [SCREEN.png]

TRACE.pkl is the original app's start-up (tools/gp150/trace_boot.py): pins, codec writes, SAI1 and the audio DMA
descriptors of the image are compared with it, as is the screen set-up; the pixels sent to the screen go into a
model of its memory, saved to SCREEN.png. Peripherals are plain registers; DWT and the RTWDOG count, the delays advance the clock,
SysTick and the audio DMA interrupt are called between instructions. The factory effects the image loads from
section d run for real: their output is compared with core.emu running the same module, and every memory access
they make outside their own windows and arguments is reported. The VOL knob is the value ADC1 reads, the encoders
are the position the quadrature decoders read. E0 (PARA) and BACK navigate as ui/gp150/gp_app.h says; the checks
read the navigation state (gp_state) and each effect's values.

The CPU is Unicorn's ARM "max" (as core.emu): its Cortex-M7 lacks the double-precision VFP the modules use. The
few M-profile register moves of the firmware are replaced in the emulated copy (_a_profile).
"""
import math
import os
import glob
import pickle
import random
import zlib
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
from unicorn import (Uc, UC_ARCH_ARM, UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE, UC_MEM_WRITE, UC_MODE_THUMB)  # noqa: E402
from unicorn import arm_const as A                       # noqa: E402
from unicorn.arm_const import (UC_ARM_REG_C1_C0_2, UC_ARM_REG_FPEXC, UC_ARM_REG_LR, UC_ARM_REG_PC,  # noqa: E402
                               UC_ARM_REG_R0, UC_ARM_REG_SP)
from core import cab, flash, htfw, library                        # noqa: E402
import emu_usb                                             # noqa: E402  (same folder)
import paths                                               # noqa: E402
import presets                                             # noqa: E402
from core.emu import ModuleEmu                             # noqa: E402
from core.project import GP150                             # noqa: E402
from decode_i2c import decode                              # noqa: E402
from gen_board_h import lcd_setup                          # noqa: E402

GPIO1, GPIO2, GPIO3 = 0x401b8000, 0x401bc000, 0x401c0000
BOOT_REQUEST, AIRCR = 0x400a4000, 0xe000ed0c
DWT_CYCCNT, WD = 0xe0001004, 0x400bc000
DMA_INT, TCD, NVIC_ISER = 0x400e8024, 0x400e9000, 0xe000e100
LPSPI4 = 0x403a0000
LPSPI1 = 0x40394000                                     # the Bluetooth SoC
LCD_CH, DMAMUX = 7, 0x400ec000
DMA_CDNE, DMA_SERQ, DCCMVAC = 0x400e801c, 0x400e801b, 0xe000ef68
FLEXSPI = 0x402a8000
PWM2 = 0x403e0000
ADC1, XBARA1, ENC1 = 0x400c4000, 0x403bc000, 0x403c8000
STUB = 0x7fff0                                             # in the ITCM, above every effect window
PARA, BACK, EDIT = (GPIO2, 26), 5, 4                       # E0 is a direct input, the others on the shift register
SAVE, LIST_SCREEN, SAVE_SCREEN = 3, 3, 4                                    # its shift register bit; GP_LIST, GP_SAVE of gp_app.h
(EDIT_ON, EDIT_MODEL, EDIT_FULL, EDIT_PREV, EDIT_NEXT, EDIT_MENU, EDIT_HOME, EDIT_NAME, EDIT_SCENE) = range(12, 21)                                # focus of the edit screen
HOME_MENU, HOME_MODE, HOME_PRESET, HOME_SCENE = range(4)
MENU_SCREEN, FULL_SCREEN, CONTROLS_SCREEN, TUNER_SCREEN, GLOBAL_SCREEN = range(6, 11)      # enum gp_screen
LIB_FLASH = 0x60800000
DST, AMP, CAB, MOD, DLY, RVB = 2, 4, 6, 8, 9, 10             # a block is a menu of the library
NR, NS, START_CHAIN = 5, 3, (5, 0, 1, 2, 4, 6, 7, 8, 9, 10, 11, -1)
FIRST = {DST: 0x03000000, MOD: 0x04000001, DLY: 0x0b000000, RVB: 0x0c000001}
CABS_FLASH = 0x609c0000
DST_PLACE = 3
CAB_PLACE, EQ_PLACE, MOD_PLACE = (START_CHAIN.index(b) for b in (6, 7, 8))
SCALE = 980586112.0
MS = 600000                                                # cycles


def u32(b, o):
    return struct.unpack_from('<I', b, o)[0]


def _a_profile(code):
    """MSR msp / control / basepri -> nop; MRS msp -> mov rd, sp; MRS ipsr -> mov rd, #0"""
    code = bytearray(code)
    for at in range(0, len(code) - 3, 2):
        h1, h2 = struct.unpack_from('<HH', code, at)
        rd = h2 >> 8 & 0xf
        if h1 & 0xfff0 == 0xf380 and h2 & 0xff00 == 0x8800 and h2 & 0xff in (8, 0x11, 0x14):
            struct.pack_into('<HH', code, at, 0xf3af, 0x8000)
        elif h1 == 0xf3ef and h2 & 0xf0ff == 0x8008:
            struct.pack_into('<HH', code, at, 0x4668 | (rd & 8) << 4 | rd & 7, 0xbf00)
        elif h1 == 0xf3ef and h2 & 0xf0ff == 0x8005:
            struct.pack_into('<HH', code, at, 0xf04f, rd << 8)
    return bytes(code)


# the chain the audio runs: struct path paths[2] of engine/gp150/fx.c, {u8 n, u8 order[12], struct chain_prog prog}
def path_at(p, sym):
    return sym['paths'] + 500 * p.uc.mem_read(sym['path_cur'], 1)[0]


def set_path(p, sym, order, n=None):
    """order: up to 12 blocks, first to last, in series; n: how many of them (all by default)"""
    at = path_at(p, sym)
    p.uc.mem_write(at, bytes([len(order) if n is None else n]) + bytes(order) + bytes(12 - len(order)))
    p.uc.mem_write(at + 16, b'\0')                       # prog.n = 0: no lanes


def get_order(p, sym):
    at = path_at(p, sym)
    return list(p.uc.mem_read(at + 1, p.uc.mem_read(at, 1)[0]))


class Screen:
    """ST7789 memory, seen as the original uses it: panel column = screen y, panel row = screen x"""
    W, H = 320, 240

    def __init__(self):
        self.pixels = [0] * (self.W * self.H)
        self.sent = []                                     # [command, data bytes / pixels]
        self.on = False

    def byte(self, dc, value, bits):
        if not dc:
            self.sent.append([value, []])
            self.on |= value == 0x29
            if value == 0x2c:
                (c0, c1), (r0, r1) = self.col, self.row
                self.window, self.at = (c0, c1, r0, r1), (c0, r0)
            return
        cmd, data = self.sent[-1]
        if cmd == 0x2c:
            if bits != 16:
                raise SystemExit('pixel data in %d-bit frames' % bits)
            (c0, c1, r0, r1), (c, r) = self.window, self.at
            self.pixels[c * self.W + r] = value            # IndexError: outside the panel
            c, r = (c + 1, r) if c < c1 else (c0, r + 1 if r < r1 else r0)
            self.at = (c, r)
            return
        data.append(value)
        if cmd in (0x2a, 0x2b) and len(data) == 4:
            ends = (data[0] << 8 | data[1], data[2] << 8 | data[3])
            if cmd == 0x2a:
                self.col = ends
            else:
                self.row = ends

    def frames(self, values):
        """16-bit pixels by DMA, after a "memory write" command"""
        for v in values:
            self.byte(1, v, 16)

    def save(self, path, zoom=3):
        from PIL import Image
        im = Image.new('RGB', (self.W, self.H))
        im.putdata([((v >> 11) * 255 // 31, (v >> 5 & 63) * 255 // 63, (v & 31) * 255 // 31) for v in self.pixels])
        im.resize((self.W * zoom, self.H * zoom), Image.NEAREST).save(path)


STORE_AT, STORE_SIZE = 0xd00000, 0x80000                   # GP_STORE_AT of ui/gp150/gp_presets.h
VFX_AT, VFX_SIZE = 0xd80000, 150 * 0x2000                   # the slots of engine/gp150/vfx.h, right after it
USER_AT, USER_SIZE = 0xeb0000, 40 * 0x3000                  # ui/gp150/gp_slots.h


class Pedal:
    def __init__(self, image, absent=0x13, store=None, slots=None):
        self.absent, self.bits, self.addr, self.lines = absent, None, None, (1, 1)   # codec bus: no ACK from `absent`
        self.uc = uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        uc.ctl_set_cpu_model(A.UC_CPU_ARM_MAX)
        for base, size in ((0, 0x80000), (0x20000000, 0x8000), (0x20200000, 0x80000), (0x80000000, 0x3000000),
                           (0x40000000, 0x2400000), (0xe0000000, 0x100000), (LIB_FLASH, 0x300000)):
            uc.mem_map(base, size)
        b = htfw.Firmware(image).data('b')
        for rec in (0x10, 0x1c):                           # the bootloader's two copies
            at, size, dest = struct.unpack_from('<III', b, rec)
            data = b[at - 0x38000:at - 0x38000 + size]
            uc.mem_write(dest, _a_profile(data) if dest == 0 else data)
        # the bootloader declares 8 MB to the flash controller: the library (at 8 MB) cannot be read before that changes
        self.library = htfw.Firmware(image).data('d')
        self.cabs = htfw.Firmware(image).data('e')
        uc.mem_write(LIB_FLASH, b'\xff' * len(self.library))
        # the preset store's area: erase and program by FlexSPI IP commands, NOR as the chip
        uc.mem_map(0x60000000 + STORE_AT, STORE_SIZE)
        uc.mem_write(0x60000000 + STORE_AT, store or b'\xff' * STORE_SIZE)
        uc.mem_map(0x60000000 + VFX_AT, VFX_SIZE)
        uc.mem_write(0x60000000 + VFX_AT, slots or b'\xff' * VFX_SIZE)
        uc.mem_map(0x60000000 + USER_AT, USER_SIZE)
        uc.mem_write(0x60000000 + USER_AT, b'\xff' * USER_SIZE)
        self.flash_ops = []                                # (command, flash offset, bytes)
        self.busy, self.wel, self.intr, self.rx = 0, False, 0, 0
        self.read_while_busy, self.flash_reads = [], 0
        uc.hook_add(UC_HOOK_MEM_READ, self._flash_read, begin=0x60000000, end=0x60ffffff)
        self.radio, self.bt_setup = None, {}               # a Radio() to answer the SPI
        self.usb = emu_usb.Controller()
        self.regs_at_boot = {FLEXSPI + 0x60: 0x2000}
        uc.mem_write(STUB, b'\xfe\xe7')                    # b .
        self.audio = True                                  # blocks arrive on their own while it runs
        self.writes = []
        self.regs = dict(self.regs_at_boot)
        self.screen = Screen()
        self.cycles = self.next_ms = self.ticked = 0
        self.keys = set()
        self.shift_down, self.shift_at, self.shift_pins = 0, 7, 0     # keys on the shift register
        self.detect = 1                                    # the input on GPIO1.22
        self.pot, self.channel = 4095, None                # VOL knob; channel of the last ADC1 conversion
        self.pedal, self.uart = 0, []                      # the EXP jack (ADC1 channel 8); bytes on LPUART1
        self.battery = 0                                    # ADC1 channel 14
        self.enc = [0] * 4                                 # decoder positions (counts)
        self.reset = False
        self.dma_on, self.cleaned = False, set()           # screen: channel 7 requests, D-cache lines cleaned
        self.transfers, self.dirty, self.painted = 0, 0, 0
        for lo, hi in ((0x40000000, 0x423fffff), (0xe0000000, 0xe00fffff)):
            uc.hook_add(UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, self._mmio, begin=lo, end=hi)
        uc.reg_write(UC_ARM_REG_C1_C0_2, 0xf << 20)
        uc.reg_write(UC_ARM_REG_FPEXC, 0x40000000)
        uc.reg_write(UC_ARM_REG_SP, 0x20007000)            # whatever the bootloader had: the app sets its own
        self.pc = u32(bytes(uc.mem_read(4, 4)), 0)

    def store(self):
        return bytes(self.uc.mem_read(0x60000000 + STORE_AT, STORE_SIZE))

    def slots(self):
        return bytes(self.uc.mem_read(0x60000000 + VFX_AT, VFX_SIZE))

    def _flash_read(self, uc, access, addr, size, value, ud):
        self.flash_reads += 1
        if self.busy:
            self.read_while_busy.append(addr)

    def _ip_command(self, uc):
        cr1 = self.regs.get(FLEXSPI + 0xa4, 0)
        seq, n, at = cr1 >> 16 & 15, cr1 & 0xffff, self.regs.get(FLEXSPI + 0xa0, 0)
        cmd = self.regs.get(FLEXSPI + 0x200 + 16 * seq, 0) & 0xff
        self.intr |= 1                                     # done
        if cmd == 0x06:
            self.wel = True
        elif cmd == 0x05:
            self.rx = (1 if self.busy else 0) | (2 if self.wel else 0)
            self.busy = max(self.busy - 1, 0)
        elif cmd == 0x9f:
            self.rx = 0x1840ef
        elif cmd in (0x35, 0x15):
            self.rx = 2 if cmd == 0x35 else 0
        elif cmd in (0x20, 0x02):
            size = 0x1000 if cmd == 0x20 else n
            self.flash_ops.append((cmd, at, size))
            if not self.wel or not (STORE_AT <= at and at + size <= VFX_AT + VFX_SIZE or
                                     USER_AT <= at and at + size <= USER_AT + USER_SIZE) \
                    or (cmd == 0x20 and at % 0x1000) or (cmd == 0x02 and (at & 255) + size > 256):
                raise SystemExit('flash command %#x at %#x, %d bytes, write enable %s' % (cmd, at, size, self.wel))
            if cmd == 0x20:
                uc.mem_write(0x60000000 + at, b'\xff' * size)
            else:
                data = b''.join(struct.pack('<I', self.regs.get(FLEXSPI + 0x180 + 4 * w, 0)) for w in range(32))
                old = bytes(uc.mem_read(0x60000000 + at, size))
                uc.mem_write(0x60000000 + at, bytes(a & b for a, b in zip(old, data)))
            self.wel, self.busy = False, 3                 # in progress for the next status reads
        else:
            raise SystemExit('unknown flash command %#x (LUT sequence %d)' % (cmd, seq))

    def _mmio(self, uc, access, addr, size, value, ud):
        a4 = addr & ~3
        if access == UC_MEM_WRITE:
            if a4 & ~0xff in (GPIO1, GPIO2, GPIO3) and a4 & 0xff in (0x84, 0x88):      # DR_SET / DR_CLEAR
                dr = self.regs.get(a4 & ~0xff, 0)
                value = dr | value if a4 & 0xff == 0x84 else dr & ~value
                addr, size, a4 = a4 & ~0xff, 4, a4 & ~0xff
            sh = (addr & 3) * 8
            mask = ((1 << (8 * size)) - 1) << sh
            new = (self.regs.get(a4, 0) & ~mask) | ((value << sh) & mask)
            self.regs[a4] = new
            self.writes.append((addr, size, value & 0xffffffff, 0))
            uc.mem_write(a4, struct.pack('<I', new & 0xffffffff))
            if emu_usb.USB1 <= a4 < emu_usb.USB1 + 0x200:
                self.usb.write(uc, a4, value, self.regs)
            if a4 == FLEXSPI + 0x60 and new >= 0x4000:
                uc.mem_write(LIB_FLASH, self.library)
                uc.mem_write(CABS_FLASH, self.cabs)
            if a4 == FLEXSPI + 0x14:                       # INTR: write one to clear
                self.intr &= ~value
            if a4 == FLEXSPI + 0xb0 and value & 1:
                self._ip_command(uc)
            if a4 == ADC1:                                 # a conversion: done at once
                self.channel = value & 0x1f
            if a4 == ADC1 + 0x48 and new & 0x80:           # and so is the calibration
                self.regs[a4] = new & ~0x80
                uc.mem_write(a4, struct.pack('<I', new & ~0x80))
            if a4 == FLEXSPI:                              # the software reset bit clears itself
                self.regs[a4] = new & ~1
                uc.mem_write(a4, struct.pack('<I', new & ~1 & 0xffffffff))
            if addr == DMA_SERQ and value == LCD_CH:
                self.dma_on = True
            if addr == DMA_CDNE and value == LCD_CH:
                self._done(uc, 0)
            if a4 == DCCMVAC:
                self.cleaned.add(value & ~31)
            if a4 == LPSPI4 + 0x1c and new & 1 and self.dma_on:
                self._screen_dma(uc)
            if a4 == GPIO2:
                if new & ~self.shift_pins & 1 << 21:       # load: the next bit read is 7
                    self.shift_at = 7
                if self.shift_pins & ~new & 1 << 11:       # clock fell
                    self.shift_at -= 1
                self.shift_pins = new
            if a4 in (GPIO3, GPIO3 + 4):
                self._i2c()
            if addr == LPSPI4 + 0x64:
                self.screen.byte(self.regs.get(GPIO2, 0) >> 1 & 1, value, (self.regs.get(LPSPI4 + 0x60, 0) & 0xfff) + 1)
            if addr == AIRCR:
                self.reset = True
                uc.emu_stop()
            return
        v = self.regs.get(a4, 0)
        if a4 == FLEXSPI + 0xe0:
            v = 3                                          # idle
        elif a4 == FLEXSPI + 0x14:
            v = self.intr | 0x40                           # room in the transmit FIFO
        elif a4 == FLEXSPI + 0xf0:
            v = 1
        elif a4 == FLEXSPI + 0x100:
            v = self.rx
        elif a4 == ADC1 + 0x20:
            v = 1                                          # conversion complete
        elif a4 == ADC1 + 0x24:
            v = self.pot if self.channel == 12 else self.pedal if self.channel == 8 else self.battery if self.channel == 14 else 0
        elif a4 == 0x4018402c:                             # LPUART1 WATER: the receive count
            v = min(len(self.uart), 4) << 24
        elif a4 == 0x4018401c:
            v = self.uart.pop(0) if self.uart else 0
        elif ENC1 <= a4 < ENC1 + 0x10000 and a4 & 0x3fff in (0xc, 0x10):
            count = self.enc[(a4 - ENC1) // 0x4000] & 0xffffffff
            v = count & 0xffff0000 if a4 & 0x3fff == 0xc else count & 0xffff     # UPOS is the high half
        elif a4 == LPSPI4 + 0x14:
            v = 1                                          # room in the FIFO, never busy
        elif a4 == DWT_CYCCNT:
            self.cycles += 60
            v = self.cycles
        elif a4 == WD:
            v |= 1 << 11 | 1 << 10                         # unlocked, reconfiguration done
        elif a4 == WD + 4:
            v = self.cycles * 32768 // (1000 * MS)       # 32 kHz
        elif a4 in (GPIO1 + 8, GPIO2 + 8, GPIO3 + 8):
            v = 0xffffffff                                 # keys released, shift register all ones
            if a4 == GPIO1 + 8 and self.radio and self.radio.say:
                v &= ~(1 << 10)                            # the module has something to say
            if a4 == GPIO1 + 8 and not self.detect:
                v &= ~(1 << 22)
            if a4 == GPIO2 + 8 and self.shift_down >> max(self.shift_at, 0) & 1:
                v &= ~(1 << 24)
            for gpio, pin in self.keys:
                if a4 == gpio + 8:
                    v &= ~(1 << pin)
            if a4 == GPIO3 + 8 and not self.regs.get(GPIO3 + 4, 0) & 1 << 5 and self.addr != self.absent:
                v &= ~(1 << 5)                             # codec ACK
        if emu_usb.USB1 <= a4 < emu_usb.USB1 + 0x200 or a4 == emu_usb.PLL_USB1:
            v = self.usb.read(a4, v)
        uc.mem_write(a4, struct.pack('<I', v & 0xffffffff))

    def _done(self, uc, bit):
        at = TCD + 32 * LCD_CH + 0x1c
        v = u32(bytes(uc.mem_read(at, 4)), 0) & ~0x80 | bit
        self.regs[at] = v
        uc.mem_write(at, struct.pack('<I', v))

    def _screen_dma(self, uc):
        """the whole major loop at once: 16-bit pixels from memory to the transmit register"""
        d = bytes(uc.mem_read(TCD + 32 * LCD_CH, 32))
        saddr, soff, attr, nbytes = struct.unpack_from('<IhHI', d)
        daddr, citer = struct.unpack_from('<I', d, 16)[0], struct.unpack_from('<H', d, 22)[0]
        csr = struct.unpack_from('<H', d, 28)[0]
        bits = (self.regs.get(LPSPI4 + 0x60, 0) & 0xfff) + 1
        if (soff, attr, nbytes, daddr, bits) != (2, 0x101, 2, LPSPI4 + 0x64, 16) or not csr & 8 \
                or self.regs.get(DMAMUX + 4 * LCD_CH) != 0x80000050 or self.sent_not_write():
            raise SystemExit('screen DMA set up wrong: %r' % ((soff, attr, nbytes, hex(daddr), bits, csr),))
        lines = set(range(saddr & ~31, saddr + 2 * citer, 32))
        self.dirty += len(lines - self.cleaned)
        self.cleaned = set()
        self.screen.frames(struct.unpack('<%dH' % citer, bytes(uc.mem_read(saddr, 2 * citer))))
        self.transfers, self.dma_on = self.transfers + 1, False
        self.painted += citer if not self.screen.on else 0
        self._done(uc, 0x80)

    def sent_not_write(self):
        return not self.screen.sent or self.screen.sent[-1][0] != 0x2c

    def _i2c(self):
        """address of the transfer on the codec bus, from the pin writes"""
        dr, gdir = self.regs.get(GPIO3, 0), self.regs.get(GPIO3 + 4, 0)
        c, d = (dr >> n & 1 if gdir >> n & 1 else 1 for n in (4, 5))
        pc, pd = self.lines
        if pc and c and pd and not d:                       # START
            self.bits, self.addr = [], None
        elif not pc and c and self.bits is not None and len(self.bits) < 8:
            self.bits.append(d)
            if len(self.bits) == 8:
                self.addr = int(''.join(map(str, self.bits[:7])), 2)
        self.lines = (c, d)

    def stub(self, fn, result=0, cycles=0):
        """replace a function; `cycles` per unit of its first argument pass at once (a delay)"""
        def hook(uc, addr, size, ud):
            if cycles:
                self.cycles += uc.reg_read(UC_ARM_REG_R0) * cycles
                if self.cycles >= self.next_ms:
                    uc.emu_stop()
            else:
                uc.reg_write(UC_ARM_REG_R0, result)
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR) | 1)
        self.uc.hook_add(UC_HOOK_CODE, hook, begin=fn, end=fn)

    def replace_clocks(self, sym):
        """Unicorn loops wrongly on register reads inside IT blocks, which the compiler puts in the GPT reset wait
        and in the delay loops: those functions are replaced (they are waveod's, in use on another pedal)"""
        self.stub(sym['system_measure_core_hz'], 600000000)
        self.stub(sym['clock_init'])
        self.stub(sym['time_delay_us'], cycles=MS // 1000)
        self.stub(sym['time_delay_ms'], cycles=MS)

    def call(self, fn):
        """run a handler between two instructions of the main program"""
        ctx = self.uc.context_save()
        self.uc.reg_write(UC_ARM_REG_LR, STUB | 1)
        limit, self.next_ms = self.next_ms, 1 << 62
        self.uc.emu_start(fn | 1, STUB, timeout=20000000)
        self.next_ms = limit
        if not self.reset:
            self.uc.context_restore(ctx)

    def call_args(self, fn, args):
        """run a function of the firmware on its own, the main program left as it was"""
        ctx = self.uc.context_save()
        for reg, v in zip((UC_ARM_REG_R0, A.UC_ARM_REG_R1), args):
            self.uc.reg_write(reg, v)
        self.uc.reg_write(UC_ARM_REG_LR, STUB | 1)
        limit, self.next_ms = self.next_ms, 1 << 62
        self.uc.emu_start(fn | 1, STUB, timeout=120000000)
        if self.uc.reg_read(UC_ARM_REG_PC) != STUB:
            raise SystemExit('%#x did not return' % fn)
        self.next_ms = limit
        self.uc.context_restore(ctx)

    def tap(self, key, sym):
        self.keys = {key}
        self.run(60, sym)
        self.keys = set()
        self.run(60, sym)

    def run(self, ms, sym):
        end = self.cycles + ms * MS
        while self.cycles < end and not self.reset:
            self.next_ms = (self.ticked + 1) * MS
            if self.cycles < self.next_ms:
                self.uc.emu_start(self.pc | 1, STUB, timeout=20000000)    # no instruction count: it breaks IT blocks
                if self.reset:
                    break
                self.pc = self.uc.reg_read(UC_ARM_REG_PC)
                if self.cycles < self.next_ms:
                    raise SystemExit('emulation stuck at %#x' % self.pc)
            while self.ticked < self.cycles // MS and not self.reset:
                self.ticked += 1
                if self.regs.get(0xe000e010, 0) & 2:
                    self.call(sym['systick_handler'])
                if self.audio and self.regs.get(NVIC_ISER, 0) & 1 << 10:
                    self.audio_block(sym)
                if self.radio and not self.radio.silent and self.regs.get(GPIO2, 0) & 1 << 9:
                    self.radio.clock(self, sym)

    def audio_block(self, sym, pattern=None):
        """one half of the ping-pong buffer: fill RX, raise the DMA interrupt, return the TX half"""
        rx = u32(bytes(self.uc.mem_read(TCD + 10 * 32 + 0x10, 4)), 0)
        tx = u32(bytes(self.uc.mem_read(TCD + 26 * 32, 4)), 0)
        if pattern is None:
            pattern = [(i << 8) | 1 for i in range(64 * 6)]
        self.uc.mem_write(rx, struct.pack('<%di' % len(pattern), *pattern))       # first half just filled
        at = TCD + 10 * 32 + 0x14                          # CITER = half way
        self.regs[at] = self.regs.get(at, 0) & 0xffff | 64 * 6 << 16
        self.regs[DMA_INT] = 1 << 10 | 1 << 26
        self.call(sym['audio_irq'])
        return struct.unpack('<128i', bytes(self.uc.mem_read(tx, 512)))


def bt_crc(d):
    """the link's CRC-8: polynomial 0x31, most significant bit first (docs/gp150/bluetooth.md)"""
    c = 0
    for b in d:
        c ^= b
        for _ in range(8):
            c = (c << 1 ^ 0x31 if c & 0x80 else c << 1) & 255
    return c


class Radio:
    """the Bluetooth SoC, as the SPI master: it clocks a block when the pedal says one is armed (GPIO2[9])"""

    def __init__(self):
        self.say = []                                      # frames to the pedal
        self.got = []                                      # (command, value) of the messages received
        self.deaf = 0                                      # misses a packet for the editor every so many blocks
        self.packets = []                                  # for the editor's characteristic
        self.acked = []                                    # ids the pedal confirmed
        self.blocks, self.silent, self.confirms = 0, False, True
        self.tid, self.setup = 0, set()

    def seal(self, body):
        return bytes([0x7f, bt_crc(body) & 0x7f]) + body

    def message(self, cmd, value):
        """a status notice of the module (type 0, as read on the pedal)"""
        d = bytes([0, 1, cmd, 0, value, 0])
        sub = bytes([1, bt_crc(d), len(d), 0]) + d
        self.tid = self.tid % 127 + 1
        self.say.append(self.seal(bytes([len(sub), 0, 0, 0, self.tid, 1]) + sub))
        return self.tid

    def midi(self, data):
        """bytes of MIDI over BLE (service 4, command 2, as read on the pedal)"""
        d = bytes([0, 4, 2, 0]) + struct.pack('<I', len(data)) + bytes(data)
        sub = bytes([1, bt_crc(d), len(d), 0]) + d
        self.tid = self.tid % 127 + 1
        self.say.append(self.seal(bytes([len(sub), 0, 0, 0, self.tid, 1]) + sub))

    def packet(self, data):
        """a packet written to the editor's characteristic (service 4, command 1)"""
        d = bytes([0, 4, 1, 0]) + struct.pack('<I', len(data)) + bytes(data)
        sub = bytes([1, bt_crc(d)]) + struct.pack('<H', len(d)) + d
        self.tid = self.tid % 127 + 1
        self.say.append(self.seal(bytes([len(sub) & 127, len(sub) >> 7, 0, 0, self.tid, 1]) + sub))

    def clock(self, p, sym):
        uc = p.uc
        rx = u32(bytes(uc.mem_read(TCD + 4 * 32 + 0x10, 4)), 0)
        tx = u32(bytes(uc.mem_read(TCD + 5 * 32, 4)), 0)
        p.bt_setup = dict(tcr=p.regs.get(LPSPI1 + 0x60), cfgr1=p.regs.get(LPSPI1 + 0x24), der=p.regs.get(LPSPI1 + 0x1c),
                          mux=(p.regs.get(DMAMUX + 16), p.regs.get(DMAMUX + 20)),
                          rx_count=struct.unpack('<H', bytes(uc.mem_read(TCD + 4 * 32 + 0x16, 2)))[0])
        out = bytes(uc.mem_read(tx, 172))
        n = out[0] | out[1] << 8
        if n:                                              # the pedal speaks
            f = out[2:2 + n]
            if f[1] != bt_crc(f[2:]) & 0x7f:
                raise SystemExit('bluetooth frame with a bad CRC: %s' % f.hex())
            if f[2] | f[3] << 7:
                d = f[12:]
                if d[:4] == b'\0\4\1\0' and self.deaf and self.blocks % self.deaf == 0:
                    f = None                               # missed, as the pedal's module does at times
                elif d[:4] == b'\0\4\1\0':                # for the editor: only the link's ACK comes back
                    self.packets.append(d[8:])
                    self.say.append(self.seal(bytes([0, 0, 0, 0, f[6], 0])))
                    f = None
            if f is None:
                pass
            elif f[2] | f[3] << 7:
                self.got.append((d[2], d[4] if len(d) > 4 else None))
                if self.confirms:
                    self.say.append(self.seal(bytes([0, 0, 0, 0, f[6], 0])))
                    sub = bytes([8, 1, d[2], 0])           # and its reply to the command
                    self.tid = self.tid % 127 + 1
                    head = bytes([len(sub) + 4, 0, 0, 0, self.tid, 1, 1, bt_crc(sub), len(sub), 0])
                    self.say.append(self.seal(head + sub))
            elif f[4] == 0:
                self.acked.append(f[6])
        f = self.say.pop(0) if not n and self.say else b''
        uc.mem_write(rx, (struct.pack('<H', len(f)) + f).ljust(172, b'\0'))
        self.blocks += 1
        p.call(sym['bt_dma_irq'])


def elf_segment(path, dest):
    with open(path, 'rb') as f:
        e = f.read()
    phoff, phnum = u32(e, 28), struct.unpack_from('<H', e, 44)[0]
    for i in range(phnum):
        typ, off, _va, pa, size = struct.unpack_from('<5I', e, phoff + 32 * i)
        if typ == 1 and pa == dest and size:
            return e[off:off + size]


def symbols(path):
    with open(path, 'rb') as f:
        e = f.read()
    shoff = u32(e, 32)
    shnum, = struct.unpack_from('<H', e, 48)
    secs = [struct.unpack_from('<10I', e, shoff + 40 * i) for i in range(shnum)]
    out = {}
    for s in (s for s in secs if s[1] == 2):
        names = secs[s[6]][4]
        for j in range(s[5] // 16):
            nm, value, _size, info = struct.unpack_from('<IIIB', e, s[4] + 16 * j)
            out[e[names + nm:e.index(b'\0', names + nm)].decode()] = value & ~1 if info & 0xf == 2 else value
    return out


def models_of(lib):
    """the models of each block as the firmware lists them: without "None", type by type; CAB's are the cabinets"""
    out = []
    for menu, row in enumerate(lib):
        es = [e for e in row if e.category != 'None'] if menu != NS else []
        types = list(dict.fromkeys(e.category for e in es))
        out.append(sorted(es, key=lambda e: types.index(e.category)))
    return out


def effects(image, sym, check, png):
    """the loaded models of the chain against core.emu, each model that can be chosen, and the screens"""
    import numpy as np
    # the windows from the official app (ours has its own copy of the table), the models from the image's section d
    project = GP150.open(paths.OFFICIAL)
    fw = htfw.Firmware(image)
    lists = models_of(library.Library(fw.data('d')).menus)
    cabs = cab.factory(fw)
    p = Pedal(image)
    p.audio = False
    p.replace_clocks(sym)
    outside = []
    p.run(1500, sym)                                      # boot loads every block; past the converters' settling

    def byte(name, i):
        return p.uc.mem_read(sym[name] + i, 1)[0]

    def count(b):
        return len(cabs) if b == CAB and lists[b] else len(lists[b])

    def loaded(b):
        return byte('model', b)

    def menu_of(b):
        v = byte('menu_of', b)
        return -1 if v == 0xff else v

    def entry_of(b, i):
        menu = menu_of(b)
        return lists[menu][0 if menu == CAB else i]

    check('every block lists its models', [byte('nmodels', b) for b in range(12)] == [count(b) + (b == 4) for b in range(12)],  # the AMP's USB Loop is the pedal's own
          
          str([byte('nmodels', b) for b in range(12)]))
    check('  and starts with the one asked for', all(entry_of(b, loaded(b)).id == FIRST[b] for b in FIRST)
          and all(loaded(b) == 0 for b in range(12) if b not in FIRST))

    def reference(b, i):
        """the block's module in the factory window of its menu, wherever the firmware put it"""
        w = project.window(menu_of(b))
        m = ModuleEmu(entry_of(b, i), w, measure=False)
        m.uc.reg_write(A.UC_ARM_REG_FPSCR, 0x03000000)
        if menu_of(b) == CAB:
            cab.load(m, cabs[i][2])
        m.init()
        return m

    def knobs(b):
        return struct.unpack('<15f', bytes(p.uc.mem_read(sym['knobs'] + 60 * b, 60)))

    def audit(b, i):
        """a second instance: a memory hook changes what Unicorn computes (IT blocks), so none on the compared one;
        here a code hook too, which makes it step one instruction at a time and compute right again. Returns the
        instructions of a block with the module off and on"""
        entry, w = entry_of(b, i), project.window(b)
        m = ModuleEmu(entry, w, measure=False)              # hooks before anything is translated
        m.uc.reg_write(A.UC_ARM_REG_FPSCR, 0x03000000)
        own = [(w.code, w.code_cap), (w.iram, w.iram_size), (w.sram, w.sram_size),
               (0x1fff0000, 0x10000), (0x20010000, 0x1300)]     # windows, stack, io / aux / knobs / arguments
        if b == CAB:
            cab.load(m, cabs[i][2])
            own.append((cab.BASE, 0x2200))
        steps = [0]

        def access(uc, kind, addr, size, value, ud):
            if not any(a <= addr < a + n for a, n in own):
                outside.append((entry.name, hex(addr)))

        def step(*a):
            steps[0] += 1
        m.uc.hook_add(UC_HOOK_CODE, step)
        m.uc.hook_add(UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, access)
        m.init()
        cost = []
        for on in (False, True):
            steps[0] = 0
            for k in range(2):
                m.process([0.1 * (-1) ** k] * 64, enabled=on)
            cost.append(steps[0] // 2)
        return cost

    dc0 = dc3 = env = np.float32(0)
    t = 0

    def block(gain=1.0, ext=None):
        """one block of a decaying pluck-like signal, loud enough to cross from word 3 to word 0; returns (TX in
        effect units, the input of the effects as the original's input stage makes it)"""
        nonlocal dc0, dc3, env, t
        n = np.arange(t, t + 64)
        t += 64
        wave = 0.35 * np.sin(2 * np.pi * 220 * n / 48000) * np.exp(-(n % 12000) / 2000)
        w0 = (wave * SCALE).astype(np.int64)
        w3 = np.clip((wave * SCALE * 10.01).astype(np.int64), -2**31, 2**31 - 1)
        rx = [int((w0 if i % 6 == 0 else w3)[i // 6]) if i % 3 == 0 else 0 for i in range(384)]
        if ext is not None:                                # words 1 / 4 and 2 / 5: the two external stereo inputs
            for k, word in enumerate((1, 4, 2, 5)):
                tone = 0.1 * (k + 1) * np.sin(2 * np.pi * (330 + 110 * k) * n / 48000)
                rx[word::6] = (tone * SCALE).astype(np.int64).tolist()
                ext[k % 2::2] += tone
        f, dry = np.float32, np.zeros(64, np.float32)
        for i in range(64):
            x0, x3 = f(rx[6 * i]), f(rx[6 * i + 3])
            dc0 = dc0 * (f(1) - f(1.1337868e-05)) + x0 * f(1.1337868e-05)
            dc3 = dc3 * (f(1) - f(1.1337868e-05)) + x3 * f(1.1337868e-05)
            x0, x3 = x0 - dc0, x3 - dc3
            env = max(env * f(0.9996), abs(x0))
            k = min(max((env - f(154464346.0)) / f(19308032.0), f(0)), f(1))
            dry[i] = (x3 / f(10.01) * (f(1) - k) + x0 * k) / f(SCALE)
        return np.array(p.audio_block(sym, rx), np.float64) / (SCALE * (gain or 1.0)), dry

    refs = {}                                             # block -> (model, the module in core.emu)

    def restart(b):
        """the pedal's module loaded again with the values it holds: no tail or phase left from before"""
        kept = bytes(p.uc.mem_read(sym['knobs'] + 60 * b, 60))
        p.call_args(sym['gp_fx_load'], (b, loaded(b)))
        p.uc.mem_write(sym['knobs'] + 60 * b, kept)

    def play(label, blocks, gain=1.0, fresh=(), outside=False):
        """the output against the modules of the chain run in series, in its order and with its switches; the
        blocks in `fresh` start again on both sides, and so does the reference of a block whose model changed"""
        st = state(p, sym)
        order = blocks_of(p, sym, st)
        for b in order:
            if b in fresh:
                restart(b)
            key = menu_of(b), loaded(b)
            if b in fresh or b not in refs or refs[b][0] != key:
                refs[b] = key, reference(b, loaded(b))
            m = refs[b][1]
            now = knobs(b)
            for q in m.entry.params:
                m.set(q.name, now[q.idx])
        p.uc.mem_write(sym['audio_irq.gain'], struct.pack('<f', gain))       # past the slow approach, checked apart
        for name, value in (('dc0', dc0), ('dc3', dc3), ('env', env)):       # other blocks may have gone by
            p.uc.mem_write(sym['audio_irq.' + name], struct.pack('<f', value))
        worst = wet = 0.0
        for _ in range(blocks):
            ext = np.zeros(128) if outside else None
            got, dry = block(gain, ext)
            left = right = [float(v) for v in dry]
            for b in order:
                left, right = refs[b][1].process(left, right, enabled=bool(st['on'][b]))
            want = np.empty(128)
            want[0::2], want[1::2] = left, right
            if outside:
                want += ext
            want = np.clip(want, -2.19, 2.19) * (1.0 if gain else 0.0)
            worst = max(worst, float(np.abs(got - want).max()))
            wet = max(wet, float(np.abs(got[0::2] - dry).max()))
        sounding = ', '.join((cabs[loaded(b)][0] if menu_of(b) == CAB else entry_of(b, loaded(b)).name)
                             for b in order if st['on'][b]) or 'nothing on'
        check('%s: output as %s run by core.emu' % (label, sounding), worst < 1e-4 and not p.reset,
              '(%d blocks, %d in the chain, difference %.1e, away from the dry signal by %.3f)'
              % (blocks, len(order), worst, wet))
        return wet

    check('  Green OD alone changes the sound', play('start', 400) > 0.002)
    play('with the external inputs (Bluetooth audio)', 40, outside=True)

    # every model of every block, loaded by the firmware itself
    offs, ons, unloaded = {}, {}, []
    for b in range(12):
        for i in range(count(b)):
            p.call_args(sym['gp_fx_load'], (b, i))
            e = entry_of(b, i)
            if u32(bytes(p.uc.mem_read(sym['process_at'] + 4 * b, 4)), 0) & ~1 != e.process & ~1 \
                    or bytes(p.uc.mem_read(project.window(b).code, len(e.code))) != e.code or loaded(b) != i:
                unloaded.append((b, e.name, i))
            if b != CAB or i in (0, count(b) - 1):
                offs[b, i], ons[b, i] = audit(b, i)
        print('     block %2d: %d models loaded and audited' % (b, count(b)), flush=True)
    check('the firmware loads every model into its window', not unloaded, str(unloaded[:6]))
    check('modules touch only their windows, the stack and their arguments', not outside, str(sorted(set(outside))[:8]))
    worst_off = {b: max(v for (bb, _i), v in offs.items() if bb == b) for b in range(12) if count(b)}
    print('     instructions a block with the module off, the dearest of each:', worst_off)
    for b in range(12):                                   # back to the ones it started with
        if count(b):
            first = next((i for i in range(count(b)) if FIRST.get(b) == entry_of(b, i).id), 0)
            p.call_args(sym['gp_fx_load'], (b, first))
    repeated(p, sym, check, play, menu_of, loaded, count)
    controls(p, sym, check, play, lists, png)
    navigation(p, sym, check, play, lists, cabs, png)
    persistence(p, image, sym, check)
    pedal_2026_12_13(image, sym, check)
    vol_ramp(p, sym, check)
    before = state(p, sym)['on']
    p.keys = {(GPIO3, 2), (GPIO3, 3)}
    p.run(300, sym)
    p.keys = set()
    p.run(100, sym)
    check('A + B released early does neither', state(p, sym)['on'] == before and not p.reset)


FIELDS = ('screen', 'sel', 'row', 'focus', 'hold', 'moving', 'at')


def repeated(p, sym, check, play, menu_of, loaded, count):
    """blocks of one menu several times over, loaded straight into the firmware: each moved into its own memory"""
    def word(at, v):
        p.uc.mem_write(at, struct.pack('<i', v))

    def chain_is(menus):
        """the 12 blocks as `menus` (-1: none), in series in that order, all on; what did not fit"""
        refused = []
        for b in range(12):
            p.call_args(sym['gp_fx_assign'], (b, 0xffffffff))
        order = []
        for b, menu in enumerate(menus):
            if menu >= 0:
                p.call_args(sym['gp_fx_assign'], (b, menu))
            if menu >= 0 and menu_of(b) == menu:
                order.append(b)
            elif menu >= 0:
                refused.append(b)
        base = sym['gp_state']
        for b in range(12):
            word(base + 28 + 4 * b, 1 if b in order else 0)                       # on
            word(base + 76 + 4 * b, order[b] if b < len(order) else -1)           # chain
            p.call_args(sym['gp_fx_enable'], (b, 1 if b in order else 0))
        set_path(p, sym, order)
        return refused

    kept = [menu_of(b) for b in range(12)], bytes(p.uc.mem_read(sym['gp_state'], 172)), \
        get_order(p, sym)
    for label, menus in (('three drives, two amps, two cabinets', [DST, DST, DST, AMP, AMP, CAB, CAB]),
                         ('two of PRE, WAH, NR, EQ, MOD and VOL', [0, 0, 1, 1, 5, 5, 7, 7, MOD, MOD, 11, 11]),
                         ('two delays and three reverbs', [DLY, DLY, RVB, RVB, RVB])):
        refused = chain_is(menus + [-1] * (12 - len(menus)))
        check('%s fit' % label, not refused, 'refused %s' % refused)
        for b in range(len(menus)):                                               # not all the same model
            if count(menu_of(b)) > 1 and b % 2:
                p.call_args(sym['gp_fx_load'], (b, (loaded(b) + b) % count(menu_of(b))))
        play(label, 60, fresh=range(len(menus)))
    refused = chain_is([0] * 12)                                                  # 57 KB of OCRAM each
    check('more blocks than the memory holds are refused, the others run', 0 < len(refused) < 12,
          '%d of 12 refused' % len(refused))
    play('as many PRE as fit', 40, fresh=range(12))
    menus, st, order = kept
    chain_is([-1] * 12)
    for b, menu in enumerate(menus):
        if menu >= 0:
            p.call_args(sym['gp_fx_assign'], (b, menu))
    p.uc.mem_write(sym['gp_state'], st)
    set_path(p, sym, order)
    on = struct.unpack('<12i', st[28:76])
    for b in range(12):
        p.call_args(sym['gp_fx_enable'], (b, on[b]))


def state(p, sym):
    v = struct.unpack('<36i', bytes(p.uc.mem_read(sym['gp_state'], 144)))
    st = dict(zip(FIELDS, v))
    st['on'], st['chain'] = v[7:19], v[19:31]
    st['preset'], st['cursor'], st['full'], st['pick'], st['changed'] = v[31:36]
    st['scene'] = u32(bytes(p.uc.mem_read(sym['gp_state'] + 172, 4)), 0)
    return st


def blocks_of(p, sym, st):
    """the blocks of the chain that sound: not those of NS, which has no model"""
    return [b for b in st['chain'] if b >= 0 and p.uc.mem_read(sym['menu_of'] + b, 1)[0] != NS]


def controls(p, sym, check, play, lists, png):
    """the VOL knob and the encoders, on the home screen with the drive selected"""
    def real(name):
        return struct.unpack('<f', bytes(p.uc.mem_read(sym[name], 4)))[0]

    def knobs(block):
        return struct.unpack('<15f', bytes(p.uc.mem_read(sym['knobs'] + 60 * block, 60)))

    def turn(e, detents, gap=100):
        """encoder e: 0 = E0 / PARA, 1..3 = the knobs"""
        for _ in range(abs(detents)):
            p.enc[e] += 4 if detents > 0 else -4
            p.run(gap, sym)

    p.pot = 2048
    p.run(200, sym)
    half = real('volume')
    check('VOL at the middle: about half the gain', abs(half - 0.5) < 0.01, '(%.3f)' % half)
    play('at half volume', 20, gain=half, fresh=range(12))
    p.pot = 2056                                           # inside the dead band
    p.run(100, sym)
    check('a flicker of the knob changes nothing', real('volume') == half)
    p.pot = 4095
    p.run(200, sym)
    check('VOL at the top: 0 dB', real('volume') == 1.0)

    entry = next(e for e in lists[DST] if e.id == FIRST[DST])
    shown = entry.params[:3]                                # the home screen's three knobs
    others = [knobs(j) for j in range(12) if j != DST]
    want = {}
    for e, q in enumerate(shown, 1):
        turn(e, 2)
        want[q.name] = min(q.default + 2 * q.step, q.max)
    check('%s: E1..E%d move %s, of this block only' % (entry.name, len(shown), ', '.join(want)),
          all(abs(knobs(DST)[q.idx] - want[q.name]) < 1e-4 for q in shown)
          and [knobs(j) for j in range(12) if j != DST] == others)
    for e, q in enumerate(shown, 1):                       # to both ends and past them
        fast = (q.max - q.min) / q.step > 200
        clicks = 220 if fast else int((q.max - q.min) / q.step) + 5
        turn(e, clicks, 20)
        top = knobs(DST)[q.idx]
        turn(e, -clicks, 20)
        if top != q.max or knobs(DST)[q.idx] != q.min:
            check('%s %s stays in its range' % (entry.name, q.name), False, '%r..%r' % (knobs(DST)[q.idx], top))
        turn(e, round((q.default - q.min) / q.step) if not fast else 20, 100 if fast else 20)
    check('  and stop at the ends of their ranges', True)


def vol_ramp(p, sym, check):
    """the ends of VOL; last: the noise it plays is not fed to core.emu, whose delay lines would then differ"""
    def real(name):
        return struct.unpack('<f', bytes(p.uc.mem_read(sym[name], 4)))[0]

    def tx():
        return p.audio_block(sym, [200000000 if i % 3 == 0 else 0 for i in range(384)])

    p.pot = 0
    p.run(200, sym)
    before = real('audio_irq.gain')
    tx()
    check('the gain moves 0.0004 a sample', abs(before - real('audio_irq.gain') - 64 * 0.0004) < 1e-5)
    for _ in range(40):
        out = tx()
    check('VOL at the bottom: silence', not any(out))
    p.pot = 4095
    p.run(200, sym)


def navigation(p, sym, check, play, lists, cabs, png):
    """E0, BACK, EDIT and E1-E3 as docs/gp150/ui_navigation.md, starting on the home screen of preset 01"""
    def st():
        return state(p, sym)

    def values(block):
        return struct.unpack('<15f', bytes(p.uc.mem_read(sym['knobs'] + 60 * block, 60)))

    def loaded(block):
        return p.uc.mem_read(sym['model'] + block, 1)[0]

    def turn(e, detents, gap=60):
        for _ in range(abs(detents)):
            p.enc[e] += 4 if detents > 0 else -4
            p.run(gap, sym)

    def e0(detents):
        turn(0, detents)

    def click(ms=100):
        p.keys = {PARA}
        p.run(ms, sym)
        p.keys = set()
        p.run(100, sym)

    def shift(bit, ms=100):
        p.shift_down = 1 << bit
        p.run(ms, sym)
        p.shift_down = 0
        p.run(100, sym)

    def foot_a():
        p.tap((GPIO3, 2), sym)

    def foot_b():
        p.tap((GPIO3, 3), sym)

    def led_a():
        # with no audio blocks the LED blinks as a warning: count one, without running it through the effects
        n = u32(bytes(p.uc.mem_read(sym['blocks'], 4)), 0)
        p.uc.mem_write(sym['blocks'], struct.pack('<I', n + 1))
        p.run(30, sym)
        return not p.uc.mem_read(sym['led_byte'], 1)[0] & 1

    def look(name):
        if png:
            p.screen.save(png.replace('.png', '-%s.png' % name))

    def order():
        return blocks_of(p, sym, st())

    def word():
        return get_order(p, sym)

    def cost():
        each = []
        for b in order():
            each.append(entry(b).cost if st()['on'][b] else 0)
        return sum(each)

    def goto(focus):
        e0(focus - st()['focus'])

    def menu_of(block):
        v = p.uc.mem_read(sym['menu_of'] + block, 1)[0]
        return -1 if v == 0xff else v

    def entry(block):
        return lists[menu_of(block)][0 if menu_of(block) == CAB else loaded(block)]

    chain = [b for b in START_CHAIN if b >= 0 and b != NS]
    s = st()
    check('home, highlight on the preset, the whole chain in order', (s['screen'], s['focus'], s['sel']) == (0, 2, DST)
          and s["chain"] == START_CHAIN and order() == chain and word() == chain, str(s))
    before = [values(b) for b in range(12)]
    e0(-2)
    click()
    check('a click on the menu button opens the menu', st()['screen'] == MENU_SCREEN, str(st()))
    look('menu')
    shift(BACK)
    e0(2)
    check('on the home screen the chain only shows: E0 selects, switches and opens nothing',
          (st()['screen'], st()['focus'], st()['sel']) == (0, 2, DST) and st()['on'] == s['on']
          and [values(b) for b in range(12)] == before, str(st()))
    click()
    e0(3)
    check('a click on the preset opens the list; E0 goes through it', (st()['screen'], st()['pick']) == (LIST_SCREEN, 3),
          str(st()))
    look('lista')
    shift(BACK)
    check('BACK leaves the list, the preset as it was', (st()['screen'], st()['preset'], st()['focus']) == (0, 0, 2)
          and [values(b) for b in range(12)] == before, str(st()))
    shift(EDIT)
    check('EDIT: the edit screen on the drive', (st()['screen'], st()['focus']) == (1, DST_PLACE), str(st()))
    look('edicao')
    click()
    check('a click on a block takes the highlight to its model', st()['focus'] == EDIT_MODEL, str(st()))

    # the models screen
    click()
    check('a click on the model opens the list, on the loaded one', (st()['screen'], st()['cursor']) == (2, loaded(DST)),
          str(st()))
    look('modelos')
    first, was = loaded(DST), values(DST)
    e0(1)
    p.run(300, sym)
    check('E0 to the next model loads it, with its default values', loaded(DST) == first + 1 == st()['cursor']
          and all(abs(values(DST)[q.idx] - q.default) < 1e-4 for q in lists[DST][first + 1].params))
    play('the next drive', 100)
    turn(2, 1)
    p.run(300, sym)
    types = [e.category for e in lists[DST]]
    at = types.index(types[first + 1]) + types.count(types[first + 1])
    check('E2 to the next type: its first model', st()['cursor'] == loaded(DST) == at, str((st()['cursor'], at)))
    look('modelos-tipo')
    play('a model of another type', 100)
    turn(3, 1)
    p.run(300, sym)
    check('E3 goes model by model', loaded(DST) == at + 1)
    shift(BACK)
    check('BACK brings the former model back, with its values',
          (st()['screen'], st()['focus'], loaded(DST)) == (1, EDIT_MODEL, first) and values(DST) == was, str(st()))
    play('the former one', 60, fresh=(DST,))
    click()
    turn(3, 2)
    click()
    check('a click keeps the one highlighted', (st()['screen'], st()['focus'], loaded(DST)) == (1, EDIT_MODEL, first + 2))
    play('another drive kept', 100)
    click()
    turn(1, 1)
    check('E1 goes to the next block of the chain', (st()['screen'], st()['sel'], st()['cursor']) == (2, AMP, loaded(AMP)),
          str(st()))
    e0(5)
    p.run(300, sym)
    check('  where E0 loads an amp, off until switched on', loaded(AMP) == 5 and st()['on'][AMP] == 0)
    foot_a()
    check('  and footswitch A switches the block on', st()['on'][AMP] == 1 and led_a())
    look('modelos-amp')
    play('amp on', 100)
    turn(1, 1)
    check('E1 to the cabinet', st()['sel'] == CAB, str(st()))
    foot_a()
    e0(7)
    p.run(300, sym)
    check('  E0 changes the cabinet', loaded(CAB) == 7 and st()['on'][CAB] == 1, cabs[loaded(CAB)][0])
    look('modelos-cab')
    play('cabinet on', 100, fresh=(CAB,))
    turn(2, 1)
    p.run(300, sym)
    check('  E2 to the acoustic bodies', loaded(CAB) == 30, cabs[loaded(CAB)][0])
    turn(2, -1)
    p.run(300, sym)
    check('  and back to the guitar cabinets', loaded(CAB) == 0, cabs[loaded(CAB)][0])
    play('first cabinet', 60)
    click()

    # DSP: the sum of the blocks that are on
    check('the DSP cost counts the blocks on', cost() <= 100, str(cost()))
    for b in (AMP, CAB, DLY, RVB, MOD, 0, 1, 5, 7, 11):      # switch on all, the dearest models of PRE and MOD
        if st()['on'][b]:
            continue
        if b in (0, MOD):
            dear = max(range(len(lists[b])), key=lambda i: lists[b][i].cost)
            p.call_args(sym['gp_fx_load'], (b, dear))
        goto(st()['chain'].index(b))
        foot_a()
        check('  block %d: %s, the sum stays within 100' % (b, 'on' if st()['on'][b] else 'refused'), cost() <= 100,
              str(cost()))
    look('dsp')
    play('many on', 60, fresh=(0, MOD))

    # the chain
    goto(DST_PLACE)
    check('E0 over a block shows it, without selecting it', st()['focus'] == DST_PLACE)
    click(700)
    check('holding E0 picks the block up', (st()['moving'], st()['at']) == (1, DST_PLACE), str(st()))
    e0(2)
    look('movendo')
    click()
    moved = [b for b in START_CHAIN if b != DST]
    moved.insert(DST_PLACE + 2, DST)
    check('a click puts it down two places on', list(st()['chain']) == moved and word() == [b for b in moved if b >= 0 and b != NS]
          and not st()['moving'], str(word()))
    play('moved', 200)
    click(700)
    check('LED A lit while a block is picked up', led_a() and st()['moving'] == 1)
    look('excluir')
    foot_a()
    check('footswitch A takes the picked block out of the chain', DST not in order() and word() == order()
          and st()['chain'][DST_PLACE + 2] == -1, str(st()['chain']))
    play('without the drive', 60)
    look('vazio')
    goto(st()['chain'].index(AMP))
    click()
    foot_a()                                               # the amp off: DSP for two drives
    goto(st()['chain'].index(NR))
    click()                                                # the gate selected
    goto(DST_PLACE + 2)
    click()                                                # the empty place
    check('a click on an empty place opens the models screen for a new block, of the menu of the one selected',
          st()['screen'] == 2 and st()['chain'][DST_PLACE + 2] == DST and menu_of(DST) == menu_of(st()['sel']) == NR,
          str((st(), menu_of(DST))))
    turn(1, -2)                                            # over NS, which has no model
    p.run(200, sym)
    check('  E1 goes through the menus', menu_of(DST) == DST and entry(DST).id == FIRST[DST], str(menu_of(DST)))
    look('adicionar')
    click()
    check('  and a click keeps the block', st()['screen'] == 1 and st()['chain'][DST_PLACE + 2] == DST
          and st()['on'][DST] and word() == order() and cost() <= 100, str((st(), word())))
    play('put back', 60, fresh=(DST,))

    # a second drive, in the free twelfth place
    goto(st()['chain'].index(DST))
    click()                                                # selected: the new one starts as a drive too
    goto(11)
    click()
    second = st()['sel']
    check('the free place takes a second drive', second not in (DST, -1) and menu_of(second) == DST == menu_of(DST)
          and st()['chain'][11] == second and st()['screen'] == 2, str((second, menu_of(second), st()['chain'])))
    turn(3, 1)
    p.run(300, sym)
    click()
    check('  with its own model, on', loaded(second) == loaded(DST) + 1 and st()['on'][second] and word() == order()
          and cost() <= 100, str((loaded(second), loaded(DST), cost())))
    look('dois-drives')
    play('two drives', 100, fresh=(DST, second))
    before_values = values(DST)
    turn(1, 3)
    check('  whose values are its own', values(second) != before_values and values(DST) == before_values)
    play('two drives, the second turned', 60)
    goto(11)
    click(700)
    foot_a()
    check('  and is taken out again, its memory freed', st()['chain'][11] == -1 and menu_of(second) == -1
          and second not in word(), str((st()['chain'], menu_of(second))))
    click()
    shift(BACK)                                            # a new block given up
    check('BACK while adding leaves the place empty', st()['screen'] == 1 and st()['chain'][11] == -1
          and word() == order(), str(st()))
    play('one drive again', 60)
    goto(st()['chain'].index(DST))
    click()                                                # the drive selected, as the rest expects
    chain, on, drive = [b for b in st()['chain'] if b >= 0], st()['on'], st()['sel']
    foot_b()
    after_b = st()['sel']
    foot_a()
    back_a = st()['sel']
    foot_a()
    check('on the edit screen footswitch B goes to the next block of the chain and A to the previous, nothing switched',
          after_b == chain[(chain.index(drive) + 1) % len(chain)] and back_a == drive
          and st()['sel'] == chain[chain.index(drive) - 1] and st()['on'] == on and not led_a(), str(st()))
    foot_b()
    shift(BACK)
    check('BACK on the block\'s controls goes back to the block in the chain',
          (st()['screen'], st()['focus']) == (1, st()['chain'].index(DST)), str(st()))
    shift(BACK)
    check('BACK leaves the edit screen', st()['screen'] == 0)
    check('LED A dark on the home screen', not led_a())
    look('inicial')

    def hold_foot(pin, ms=800):
        p.keys = {(GPIO3, pin)}
        p.run(ms, sym)
        p.keys = set()
        p.run(100, sym)

    shift(SAVE)
    check('SAVE opens the save screen on the current preset', st()['screen'] == SAVE_SCREEN and st()['pick'] == 0, str(st()))
    look('salvar')
    shift(SAVE)
    check('SAVE again writes it and goes back', st()['screen'] == 0 and st()['preset'] == 0 and not st()['changed'], str(st()))
    erases = [o for o in p.flash_ops if o[0] == 0x20]
    check('the first save writes the preset into the erased store, erasing nothing',
          not erases and p.flash_ops and p.store()[:4] == b'WVS1', '(%d commands)' % len(p.flash_ops))
    check('no read of the flash while it was busy', not p.read_while_busy, str(p.read_while_busy[:4]))
    before_blocks = p.flash_reads
    for _ in range(4):
        p.audio_block(sym)
    check('the audio interrupt, every block of the chain in it, reads nothing from the flash',
          p.flash_reads == before_blocks, '(%d reads)' % (p.flash_reads - before_blocks))
    left = (st()['chain'], st()['on'], st()['sel'], [values(b) for b in range(12)], [loaded(b) for b in range(12)])
    hold_foot(3)
    check('footswitch B held: the next preset, with its own models',
          st()['preset'] == 1 and st()['on'][MOD] == 1 and loaded(DST) == first_of(lists, DST), str(st()))
    look('preset')
    play('preset 02', 40, fresh=range(12))
    hold_foot(2)
    p.run(300, sym)
    check('footswitch A held goes back, to the preset as it was saved',
          st()['preset'] == 0 and (st()['chain'], st()['on'], st()['sel'], [values(b) for b in range(12)],
                                   [loaded(b) for b in range(12)]) == left, str(st()))
    play('back on 01', 60, fresh=range(12))
    saved = values(DST)
    turn(1, 3)
    check('a turned value marks the preset as changed', values(DST) != saved and st()['changed'] == 1, str(st()))
    foot_b()
    foot_a()
    check('what was not saved is gone when the preset is left', values(DST) == saved and not st()['changed'])
    for _ in range(4):
        foot_b()                                           # a press on the home screen: the next preset
    check('preset 05, an amp with its cabinet', st()['preset'] == 4 and st()['on'][AMP] and st()['on'][CAB]
          and cost() <= 100, str(cost()))
    look('amp')
    play('preset 05', 100, fresh=range(12))
    for _ in range(4):
        foot_a()


def pedal_2026_12_13(image, sym, check):
    """what the owner found missing on the pedal: the preset kept, the GLOBAL key, up to 4 blocks a footswitch"""
    def start(store=None):
        q = Pedal(image, store=store)
        q.audio = False
        q.replace_clocks(sym)
        q.run(1500, sym)
        return q

    def tap(q, pin):
        q.keys = {(GPIO3, pin)}
        q.run(100, sym)
        q.keys = set()
        q.run(150, sym)

    def shift(q, bit):
        q.shift_down = 1 << bit
        q.run(100, sym)
        q.shift_down = 0
        q.run(100, sym)

    q = start()
    for _ in range(3):
        tap(q, 3)                                          # footswitch B: the next preset
    writes = len(q.flash_ops)
    check('stepping through presets writes nothing at once', state(q, sym)['preset'] == 3 and not writes,
          str((state(q, sym)['preset'], writes)))
    q.run(2500, sym)
    check('the preset in use is written 2 s later, once', len(q.flash_ops) > 0, str(len(q.flash_ops)))
    r = start(q.store())
    check('  and is the one loaded at the next start', state(r, sym)['preset'] == 3 and not r.flash_ops,
          str(state(r, sym)))

    shift(r, 2)
    check('the GLOBAL key opens GLOBAL', state(r, sym)['screen'] == 10, str(state(r, sym)))
    shift(r, 2)
    check('  and closes it, back to the home screen', state(r, sym)['screen'] == 0, str(state(r, sym)))

    r.uc.mem_write(sym['gp_state'], struct.pack('<i', 8))  # CONTROLES
    r.uc.mem_write(sym['gp_state'] + 12, struct.pack('<i', 0))
    r.uc.mem_write(sym['gp_state'] + 180, struct.pack('<ii', 0, 0))
    r.run(100, sym)
    for _ in range(6):
        tap(r, 2)                                          # footswitch A on six blocks in a row
        r.enc[0] += 4
        r.run(100, sym)
    a = u32(bytes(r.uc.mem_read(sym['gp_state'] + 180, 4)), 0)
    check('a footswitch takes 4 blocks at most', bin(a).count('1') == 4, hex(a))


def persistence(p, image, sym, check):
    """the preset store across a power cycle, and an area that is not ours"""
    def contents(q):
        st = state(q, sym)
        return (st['preset'], st['chain'], st['on'], st['sel'], bytes(q.uc.mem_read(sym['knobs'], 720)),
                bytes(q.uc.mem_read(sym['model'], 12)))

    def start(store):
        q = Pedal(image, store=store)
        q.audio = False
        q.replace_clocks(sym)
        q.run(1500, sym)
        return q

    q = start(p.store())                                    # p is on 01, as saved above
    check('after a power cycle the saved preset is as it was, with nothing written to read it',
          contents(q) == contents(p) and not q.flash_ops, str(state(q, sym)))
    # the area as the s5 build left it: its record store's header, sectors in use and superseded ones
    old = bytearray(b'\xff' * STORE_SIZE)
    struct.pack_into('<HHHHIHHHHHH', old, 0, 0x8f9a, 0xffff, 1, 0xffff, STORE_SIZE, 0x1000, 0x100, 128, 3, 0x1c, 0x54c)
    for sector in range(1, 128):
        struct.pack_into('<H', old, sector * 0x1000, 0x8e80)
    for sector in (1, 2):
        struct.pack_into('<H', old, sector * 0x1000, 0x8e8a)
        old[sector * 0x1000 + 0x1c:sector * 0x1000 + 0xf00] = bytes(range(256)) * 14 + bytes(range(0xf00 - 0x1c - 3584))

    def save_twice(q):
        for _ in range(2):
            q.shift_down = 1 << SAVE
            q.run(100, sym)
            q.shift_down = 0
            q.run(100, sym)
        return u32(bytes(q.uc.mem_read(sym['gp_state'] + 168, 4)), 0)

    q = start(bytes(old))
    failed = save_twice(q)
    check('the area the s5 build left is taken over: the preset is written', not failed and b'WVS1' in q.store()
          and state(q, sym)['screen'] == 0, str((failed, len(q.flash_ops))))
    r = start(q.store())
    check('  and after a power cycle it is read and can be written again', contents(r) == contents(q)
          and not save_twice(r), str(state(r, sym)))
    foreign = bytes(range(256)) * (STORE_SIZE // 256)
    q = start(foreign)
    for _ in range(2):
        q.shift_down = 1 << SAVE
        q.run(100, sym)
        q.shift_down = 0
        q.run(100, sym)
    failed = u32(bytes(q.uc.mem_read(sym['gp_state'] + 168, 4)), 0)
    check('other data where the presets go: saving refuses and says so, nothing is erased',
          state(q, sym)['screen'] == SAVE_SCREEN and failed == 1 and not q.flash_ops and q.store() == foreign,
          str((state(q, sym)['screen'], failed, len(q.flash_ops))))


def scenes(image, sym, check, png):
    """the four scenes of a preset, the pages of values and the edit screen's own buttons"""
    def st():
        return state(q, sym)

    def values(block):
        return struct.unpack('<15f', bytes(q.uc.mem_read(sym['knobs'] + 60 * block, 60)))

    def turn(e, detents):
        for _ in range(abs(detents)):
            q.enc[e] += 4 if detents > 0 else -4
            q.run(60, sym)

    def click():
        q.keys = {PARA}
        q.run(100, sym)
        q.keys = set()
        q.run(100, sym)

    def shift(bit):
        q.shift_down = 1 << bit
        q.run(100, sym)
        q.shift_down = 0
        q.run(100, sym)

    def goto(focus):
        for _ in range(40):
            if st()['focus'] == focus:
                return
            turn(0, 1)
        raise SystemExit('focus %d not reached' % focus)

    def next_scene():
        goto(EDIT_SCENE)
        click()

    def start(store=None):
        p = Pedal(image, store=store)
        p.audio = False
        p.replace_clocks(sym)
        p.run(1500, sym)
        return p

    q = start()
    shift(EDIT)
    click()                                                # the drive: on to its model
    check('the preset starts on scene A', (st()['scene'], st()['focus'], st()['on'][DST]) == (0, EDIT_MODEL, 1), str(st()))
    gain = values(DST)
    next_scene()
    check('the scene button goes to B, the preset as it was', (st()['scene'], st()['on'][DST], st()['changed']) == (1, 1, 0)
          and values(DST) == gain, str(st()))
    goto(EDIT_ON)
    click()                                                # the drive off, in B
    turn(1, 3)
    b_values = values(DST)
    next_scene()
    check('C has the drive on with the value of before', (st()['scene'], st()['on'][DST]) == (2, 1) and values(DST) == gain
          and b_values != gain, str(st()))
    next_scene()
    next_scene()
    check('  and so has A', (st()['scene'], st()['on'][DST]) == (0, 1) and values(DST) == gain, str(st()))
    next_scene()
    check('B again: the drive off, its own value', (st()['scene'], st()['on'][DST]) == (1, 0) and values(DST) == b_values,
          str(st()))
    shift(SAVE)
    shift(SAVE)
    r = start(q.store())
    q_saved, q = q, r
    check('saved on B: after a power cycle it comes back on B', (st()['scene'], st()['on'][DST]) == (1, 0)
          and values(DST) == b_values, str(st()))
    shift(EDIT)
    next_scene(), next_scene(), next_scene()
    check('  with A as it was', (st()['scene'], st()['on'][DST]) == (0, 1) and values(DST) == gain, str(st()))

    # pages of three values, and the buttons of the top bar
    amp_place = st()['chain'].index(AMP)
    goto(amp_place)
    click()
    many = []
    for model in range(12):                                # an amp with more than three values
        q.call_args(sym['gp_fx_load'], (AMP, model))
        goto(EDIT_ON)
        goto(EDIT_MODEL)
        probe = values(AMP)
        turn(0, 2)                                         # over the full editor's button
        if st()['focus'] == EDIT_NEXT:
            many.append(model)
            break
        goto(EDIT_MODEL)
    check('an amp with a second page: the right arrow is reachable, the left one is not', bool(many), str(st()))
    if many:
        click()
        check('  the arrow turns the page', (st()['row'], st()['sel']) == (1, AMP), str(st()))
        turn(1, 3)
        changed = [k for k in range(15) if values(AMP)[k] != probe[k]]
        check('  E1 then moves a value of the second page', len(changed) == 1, str(changed))
        if png:
            q.screen.save(png.replace('.png', '-pagina2.png'))
        goto(EDIT_PREV)
        click()
        check('  and the left one goes back', st()['row'] == 0, str(st()))
    goto(EDIT_NAME)
    click()
    check('the preset name opens the list', st()['screen'] == LIST_SCREEN, str(st()))
    shift(BACK)
    shift(SAVE)
    check('the SAVE key opens the save screen', st()['screen'] == SAVE_SCREEN, str(st()))
    shift(BACK)
    goto(EDIT_HOME)
    click()
    check('the home button leaves the edit screen', st()['screen'] == 0, str(st()))


def bluetooth(image, sym, check, png):
    """the BT key, the SPI link with a simulated module and the setting kept (docs/gp150/bluetooth.md)"""
    def start(store=None):
        p = Pedal(image, store=store)
        p.audio = False
        p.replace_clocks(sym)
        p.radio = Radio()
        p.run(1500, sym)
        return p

    q = start()

    def status():
        return struct.unpack('<i', bytes(q.uc.mem_read(sym['gp_status'] + 52, 4)))[0]

    def shift(bit):
        q.shift_down = 1 << bit
        q.run(100, sym)
        q.shift_down = 0
        q.run(100, sym)

    r = q.radio
    check('bluetooth: at boot only the query 0x0E goes, BT off', [c for c, _ in r.got] == [0x0e] and status() == 0,
          str(r.got))
    want = dict(tcr=0xc0000007, cfgr1=0, der=3, mux=(0x8000000d, 0x8000000e), rx_count=172)
    check('bluetooth: LPSPI1 slave, mode 3, 172 bytes by eDMA 4 and 5', q.bt_setup == want, str(q.bt_setup))
    check('bluetooth: GPIO2.8 and 2.9 outputs', q.regs.get(GPIO2 + 4, 0) >> 8 & 3 == 3)
    del r.got[:]
    shift(1)
    check('bluetooth: the BT key asks classic and BLE on', sorted(set(r.got)) == [(1, 1), (7, 1)], str(r.got))
    check('bluetooth: shown as asked', status() == 1, str(status()))
    q.run(1200, sym)
    check('bluetooth: asked again while the module says nothing', r.got.count((1, 1)) >= 3, str(r.got))
    ids = [r.message(3, 1), r.message(6, 1)]
    q.run(200, sym)
    check('bluetooth: the module\'s notices are acknowledged', r.acked[-2:] == ids, '%s %s' % (r.acked, ids))
    check('bluetooth: shown as on', status() == 2, str(status()))

    def led():
        seen = []
        for _ in range(12):
            q.run(100, sym)
            seen.append(q.regs.get(GPIO2, 0) >> 15 & 1)
        return seen

    seen = led()
    check('bluetooth: the LED (GPIO2.15) blinks while waiting', 0 in seen and 1 in seen, str(seen))
    r.message(3, 7)
    q.run(100, sym)
    check('bluetooth: a phone on the classic radio shows as connected', status() == 3, str(status()))
    seen = led()
    check('bluetooth: the LED stays lit while connected', all(seen), str(seen))
    r.message(3, 1)
    q.run(100, sym)
    check('bluetooth: back to on when it leaves', status() == 2, str(status()))
    del r.got[:]
    q.run(1500, sym)
    check('bluetooth: confirmed, nothing more is sent', r.got == [], str(r.got))
    r.message(0x0b, 1)
    q.run(100, sym)
    check('bluetooth: a phone connected shows', status() == 3, str(status()))
    if png:
        q.screen.save(png.replace('.png', '-bt.png'))

    def blocks_on():
        v = struct.unpack('<31i', bytes(q.uc.mem_read(sym['gp_state'], 124)))      # on[12] at 7, chain[12] at 19
        return [v[7 + b] for b in v[19:31] if b >= 0]

    def editor(op, tag, data=b'', ms=1500):
        """a request over BLE -> (its ACK came, {tag: object}); each object is acknowledged"""
        body = struct.pack('<BBHHH', op, tag >> 12, tag, tag, len(data) + 4) + data
        msg = flash.message(body)
        r.packet(r.seal(bytes([len(msg), 0, 0, 0, 0x55, 0]) + msg))
        del r.packets[:]
        q.run(ms, sym)
        acked, objects, parts = False, {}, b''
        for f in r.packets:
            if f[1] != bt_crc(f[2:]) & 0x7f or len(f) > 128:
                raise SystemExit('a bad packet for the editor: %s' % f.hex())
            if not f[2] | f[3]:
                acked |= f[6] == 0x55
                continue
            off = f[4] | f[5] << 7
            parts = parts * (off > 0) + f[8:]
            if len(parts) == f[2] | f[3] << 7:
                objects[struct.unpack_from('<H', parts, 6)[0]] = parts[12:]
        return acked, objects

    r.message(6, 7)                                        # somebody on the BLE side
    q.run(100, sym)
    acked, got = editor(3, 0x3011, b'\xff\xff\1')
    check('bluetooth, editor: the preset in use', acked and len(got.get(0x3011, b'')) == 1124, str({hex(t): len(o) for t, o in got.items()}))
    acked, got = editor(3, 0x1010, ms=2500)
    check('bluetooth, editor: the list of presets', acked and len(got.get(0x1010, b'')) == 4000)
    r.deaf = 5
    acked, got = editor(3, 0x1010, ms=6000)
    check('bluetooth, editor: whole with a module that misses frames', acked and len(got.get(0x1010, b'')) == 4000)
    r.deaf = 0
    drive = q.uc.mem_read(sym['gp_state'] + 28 + 4 * 2, 1)[0]
    acked, got = editor(0, 0x3031, bytes([2, not drive, 0, 0]))
    check('bluetooth, editor: the drive switched', acked and q.uc.mem_read(sym['gp_state'] + 28 + 4 * 2, 1)[0] != drive
          and got.get(0x3070, b'')[:1] == b'\1', str(got))
    editor(0, 0x3031, bytes([2, drive, 0, 0]))
    r.message(6, 1)
    q.run(100, sym)

    before = blocks_on()
    for envelope in ([], [0x80, 0x80]):
        name = 'with' if envelope else 'without'
        r.midi(envelope + [0xb0, 43, 0])
        q.run(200, sym)
        check('bluetooth MIDI %s envelope: CC 43 = 0, first block off' % name, blocks_on() == [0] + before[1:],
              '%s %s' % (before, blocks_on()))
        r.midi(envelope + [0xb0, 43, 127])
        q.run(200, sym)
        check('bluetooth MIDI %s envelope: CC 43 = 127, first block on' % name, blocks_on() == [1] + before[1:],
              str(blocks_on()))
    if not before[0]:
        r.midi([0xb0, 43, 0])
        q.run(200, sym)

    q2 = start(q.store())
    check('bluetooth: kept on across a restart', (1, 1) in q2.radio.got and (7, 1) in q2.radio.got, str(q2.radio.got))

    r.message(0x0b, 0)
    q.run(100, sym)
    del r.got[:]
    shift(1)
    check('bluetooth: the key again asks both off', sorted(set(r.got)) == [(1, 0), (7, 0)], str(r.got))
    r.message(3, 0)
    r.message(6, 0)
    q.run(200, sym)
    del r.got[:]
    q.run(1500, sym)
    check('bluetooth: off and quiet', status() == 0 and r.got == [], '%d %s' % (status(), r.got))

    r.silent = True                                        # a module that never gives the clock
    shift(1)
    q.run(700, sym)
    r.silent = False
    del r.got[:]
    q.run(1500, sym)
    check('bluetooth: a module that does not clock is given up and asked later', (1, 1) in r.got, str(r.got))

    r.confirms = False                                     # and one that never acknowledges
    del r.got[:]
    q.run(2000, sym)
    check('bluetooth: without ACKs the switches keep going', r.got.count((1, 1)) >= 3 and r.got.count((7, 1)) >= 3,
          str(r.got))
    q.radio.say = [b'\x7f' + bytes(range(1, 60)), b'']
    q.run(200, sym)
    check('bluetooth: a broken frame changes nothing', status() == 1 and not q.reset, str(status()))


def stomp_and_menu(image, sym, check, png):
    """stomp mode and its blocks, the full editor, the tuner and the global settings"""
    def start(store=None):
        p = Pedal(image, store=store)
        p.audio = False
        p.replace_clocks(sym)
        p.run(1500, sym)
        return p

    q = start()

    def st():
        return state(q, sym)

    def extra():
        v = struct.unpack('<7i', bytes(q.uc.mem_read(sym['gp_state'] + 176, 28)))
        return dict(zip(('stomp', 'a', 'b', 'brightness', 'a4', 'confirm', 'update'), v))

    def turn(e, detents):
        for _ in range(abs(detents)):
            q.enc[e] += 4 if detents > 0 else -4
            q.run(60, sym)

    def click():
        q.keys = {PARA}
        q.run(100, sym)
        q.keys = set()
        q.run(100, sym)

    def mode():                                            # E0 held on the home screen: the next mode
        q.keys = {PARA}
        q.run(800, sym)
        q.keys = set()
        q.run(100, sym)

    def shift(bit):
        q.shift_down = 1 << bit
        q.run(100, sym)
        q.shift_down = 0
        q.run(100, sym)

    def goto(focus):
        for _ in range(40):                                # one detent at a time: arrows may be passed over
            if st()['focus'] == focus:
                return
            turn(0, 1)
        raise SystemExit('focus %d not reached: %s' % (focus, st()))

    def feet(pins, ms):
        q.keys = {(GPIO3, pin) for pin in pins}
        q.run(ms, sym)
        q.keys = set()
        q.run(100, sym)

    def leds():
        n = u32(bytes(q.uc.mem_read(sym['blocks'], 4)), 0)
        q.uc.mem_write(sym['blocks'], struct.pack('<I', n + 1))
        q.run(30, sym)
        v = q.uc.mem_read(sym['led_byte'], 1)[0]
        return not v & 1, not v & 8

    def look(name):
        if png:
            q.screen.save(png.replace('.png', '-%s.png' % name))

    check('the footswitches start in preset mode, drive and delay given to them',
          (extra()['stomp'], extra()['a'], extra()['b']) == (0, 1 << DST, 1 << DLY), str(extra()))
    mode()
    check('E0 held on the home screen: stomp mode, the same preset',
          extra()['stomp'] == 1 and st()['preset'] == 0, str((extra(), st()['preset'])))
    check('  LED A lit (the drive is on), LED B dark', leds() == (True, False), str(leds()))
    r = start(q.store())
    q, before = r, q
    check('  the mode is kept through a power cycle', extra()['stomp'] == 1 and not q.read_while_busy, str(extra()))
    q = before
    feet((2,), 100)
    feet((3,), 100)
    check('  A turns the drive off and B the delay on', (st()['on'][DST], st()['on'][DLY], st()['preset']) == (0, 1, 0)
          and st()['changed'] == 1, str(st()))
    check('  and the LEDs follow', leds() == (False, True), str(leds()))
    look('stomp')
    mode()
    check('E0 held again: scene mode, the same preset', extra()['stomp'] == 2 and st()['preset'] == 0 and st()['scene'] == 0,
          str((extra(), st())))
    look('scenes')
    feet((3,), 100)
    check('  B goes to the next scene', (st()['scene'], st()['preset']) == (1, 0), str(st()))
    feet((2,), 100)
    feet((2,), 100)
    check('  A to the one before, around to D', (st()['scene'], st()['preset']) == (3, 0), str(st()))
    feet((3,), 100)
    check('  and B around to A, the blocks as A had them',
          (st()['scene'], st()['on'][DST], st()['on'][DLY]) == (0, 0, 1), str(st()))
    mode()
    check('E0 held a third time: back to the presets, the blocks as they were left', extra()['stomp'] == 0
          and (st()['on'][DST], st()['on'][DLY], st()['preset']) == (0, 1, 0), str((extra(), st())))
    for presses, name in ((1, 'stomp'), (2, 'scene')):
        for _ in range(presses):
            mode()
        shift(5)
        check('BACK in %s mode: the presets again' % name, (extra()['stomp'], st()['screen'], st()['preset']) == (0, 0, 0),
              str((extra(), st())))
    feet((3,), 100)
    check('  where a tap of B is the next preset', st()['preset'] == 1, str(st()))
    feet((3,), 800)
    check('  B held: the next preset, no other mode', (st()['preset'], extra()['stomp']) == (2, 0), str((extra(), st())))
    feet((2,), 800)
    check('  A held: the one before', (st()['preset'], extra()['stomp']) == (1, 0), str((extra(), st())))
    feet((2,), 100)

    # CONTROLES: which blocks each footswitch has, saved with the preset
    goto(HOME_MENU)
    click()
    goto(3)
    click()
    order = blocks_of(q, sym, st())
    check('the menu leads to CONTROLES, on the selected block', (st()['screen'], st()['focus'])
          == (CONTROLS_SCREEN, order.index(st()['sel'])), str(st()))
    goto(order.index(MOD))
    check('  LEDs off: that block is of no footswitch', leds() == (False, False), str(leds()))
    feet((2,), 100)
    check('  footswitch A gives it the block, and its LED says so', extra()['a'] == (1 << DST) | (1 << MOD)
          and leds() == (True, False), str((extra(), leds())))
    goto(order.index(RVB))
    feet((3,), 100)
    check('  and B', extra()['b'] == (1 << DLY) | (1 << RVB), str(extra()))
    click()
    check('  a click goes through none, A, B, both', extra()['a'] >> RVB & 1 == 1 and extra()['b'] >> RVB & 1 == 1,
          str(extra()))
    given = extra()['a'], extra()['b']
    look('controles')
    shift(SAVE)
    shift(SAVE)
    check('  SAVE stores them with the preset and comes back', st()['screen'] == CONTROLS_SCREEN and not st()['changed'],
          str(st()))
    r = start(q.store())
    q, before = r, q
    check('  after a power cycle they are there', (extra()['a'], extra()['b']) == given, str(extra()))
    mode()
    feet((2,), 100)
    check('  in stomp mode A turns its blocks together, as the first one (on: all off)',
          (st()['on'][DST], st()['on'][MOD], st()['on'][RVB]) == (0, 0, 0), str(st()))
    feet((2,), 100)
    check('  and all on together', (st()['on'][DST], st()['on'][MOD], st()['on'][RVB]) == (1, 1, 1), str(st()))
    mode()

    # the full editor
    q = start()
    shift(EDIT)
    click()
    goto(EDIT_FULL)
    click()
    check('EDIT ^ opens the full editor, on the first row', (st()['screen'], st()['focus'], st()['row'])
          == (FULL_SCREEN, 1, 0), str(st()))
    look('editor')
    was = bytes(q.uc.mem_read(sym['knobs'] + 60 * DST, 60))
    turn(2, 3)
    now = bytes(q.uc.mem_read(sym['knobs'] + 60 * DST, 60))
    check('  E2 moves the second value of the row', sum(was[4 * k:4 * k + 4] != now[4 * k:4 * k + 4]
          for k in range(15)) == 1 and st()['changed'] == 1)
    goto(0)
    click()
    check('  a click on ON turns the block off', st()['on'][DST] == 0, str(st()))
    shift(BACK)
    check('  BACK goes back to the edit screen, on the button', (st()['screen'], st()['focus']) == (1, EDIT_FULL),
          str(st()))
    goto(EDIT_MENU)
    click()
    check('the menu button of the edit screen', st()['screen'] == MENU_SCREEN, str(st()))
    shift(BACK)

    # the tuner: A + B; a 110 Hz string
    feet((2, 3), 200)
    check('A + B pressed and released: the tuner', st()['screen'] == TUNER_SCREEN and not q.reset, str(st()))
    t = [0]

    def string(hz, blocks):
        out = None
        for _ in range(blocks // 8):
            for _ in range(8):
                wave = [int(0.02 * SCALE * math.sin(2 * math.pi * hz * (t[0] + i) / 48000)) for i in range(64)]
                t[0] += 64
                out = q.audio_block(sym, [(wave[i // 6] if i % 6 == 0 else int(wave[i // 6] * 10.01))
                                          if i % 3 == 0 else 0 for i in range(384)])
            q.run(10, sym)
        return out

    def reading():
        return struct.unpack('<5i', bytes(q.uc.mem_read(sym['gp_status'] + 32, 20)))

    out = string(110.0, 128)
    valid, note, octave, cents, hz10 = reading()
    check('  a 110 Hz string reads as A2', valid == 1 and (note, octave) == (9, 2) and abs(cents) <= 2
          and abs(hz10 - 1100) <= 2, str(reading()))
    check('  with the output muted', max(abs(v) for v in out) / SCALE < 1e-4, str(max(abs(v) for v in out)))
    look('afinador')
    turn(1, 10)
    out = string(110.0, 128)
    check('  E1 moves A4: at 450 Hz the same string is flat', extra()['a4'] == 450 and reading()[0] == 1
          and reading()[3] < -30, str((extra()['a4'], reading())))
    turn(1, -10)
    feet((2,), 100)
    check('a footswitch leaves the tuner, back to where it was', st()['screen'] == 0 and extra()['a4'] == 440, str(st()))
    out = string(110.0, 64)
    check('  and the guitar sounds again', max(abs(v) for v in out) / SCALE > 0.01)

    # GLOBAL
    def val3():
        return struct.unpack('<h', bytes(q.uc.mem_read(PWM2 + 0x16, 2)))[0]

    check('the backlight as the original\'s brightness 100', val3() == 16441, str(val3()))
    goto(HOME_MENU)
    click()
    goto(4)
    click()
    check('the menu leads to GLOBAL', st()['screen'] == GLOBAL_SCREEN, str(st()))
    look('global')
    OUTPUT, TEMPO, DISPLAY, FEET, TUNE, RADIO, ABOUT, RESET, UPDATE = range(9)      # the items of GLOBAL

    def more():
        v = struct.unpack('<5i', bytes(q.uc.mem_read(sym['gp_state'] + 212, 20)))
        return dict(zip(('off', 'dark', 'used_at', 'wipe', 'done'), v))

    def open_global():
        goto(HOME_MENU)
        click()
        goto(4)
        click()

    goto(DISPLAY)
    turn(1, -3)
    check('  E1 on TELA dims the screen', extra()['brightness'] == 70
          and val3() == (16441 + 18750) * 70 // 100 - 18750, str((extra(), val3())))
    turn(2, 1)
    check('  E2: it goes dark after 1 minute', more()['off'] == 1 and not more()['dark'], str(more()))
    goto(TUNE)
    turn(1, 2)
    goto(FEET)
    turn(1, 1)
    check('  AFINADOR takes the reference, PEDAIS the mode', (extra()['a4'], extra()['stomp']) == (442, 1), str(extra()))
    goto(RADIO)
    ops = len(q.flash_ops)
    click()
    on = u32(bytes(q.uc.mem_read(sym['gp_state'] + 204, 4)), 0)
    click()
    off = u32(bytes(q.uc.mem_read(sym['gp_state'] + 204, 4)), 0)
    check('  BLUETOOTH turns the radio on and off', (on, off) == (1, 0), str((on, off)))
    goto(ABOUT)
    look('global-sobre')
    shift(BACK)
    check('  leaving writes them to the store', st()['screen'] == MENU_SCREEN and len(q.flash_ops) > ops
          and not q.read_while_busy, str((len(q.flash_ops), q.read_while_busy[:3])))
    q = start(q.store())
    check('  they are back after a power cycle', (extra()['brightness'], extra()['a4'], extra()['stomp'], more()['off'])
          == (70, 442, 1, 1) and val3() == (16441 + 18750) * 70 // 100 - 18750, str((extra(), val3(), more())))

    def lang():
        return u32(bytes(q.uc.mem_read(sym['gp_state'] + 244, 4)), 0)

    open_global()
    goto(DISPLAY)
    turn(3, 1)
    look('global-portugues')
    check('  E3 on DISPLAY: the screen in Portuguese', lang() == 1, str(lang()))
    shift(BACK)
    q = start(q.store())
    check('  and still after a power cycle', lang() == 1, str(lang()))

    # dark: the last control touched made a minute old
    q.uc.mem_write(sym['gp_state'] + 220, struct.pack('<i', more()['used_at'] - 60000))
    q.run(100, sym)
    check('a minute with nothing touched: the backlight goes out', more()['dark'] == 1 and val3() == -18750,
          str((more(), val3())))
    shift(BACK)                                             # nothing to leave on the home screen
    check('  and a key lights it again', more()['dark'] == 0 and val3() == (16441 + 18750) * 70 // 100 - 18750,
          str((more(), val3())))

    # reset: the settings only, then everything
    open_global()
    goto(RESET)
    click()
    check('one click on RESET only asks', extra()['confirm'] == 1 and extra()['brightness'] == 70, str(extra()))
    click()
    check('two: the settings as from the factory', (extra()['brightness'], extra()['a4'], extra()['stomp'],
          more()['off'], more()['done']) == (100, 440, 0, 0, 1) and val3() == 16441 and lang() == 0,
          str((extra(), more(), lang())))
    shift(BACK)
    shift(BACK)
    factory = st()['on'][DST]
    shift(EDIT)
    goto(EDIT_ON)
    click()
    shift(SAVE)
    shift(SAVE)
    q = start(q.store())
    check('a preset saved with the drive off', st()['on'][DST] == 1 - factory, str(st()))
    open_global()
    goto(RESET)
    turn(1, 1)
    click()
    look('global-reset')
    click()
    check('RESET ALL: the factory preset is back', st()['on'][DST] == factory and more()['done'] == 1
          and not q.read_while_busy, str((st(), more())))
    q = start(q.store())
    check('  and stays after a power cycle', st()['on'][DST] == factory, str(st()))
    open_global()
    goto(UPDATE)
    click()
    check('one click on UPDATE only asks', extra()['confirm'] == 1 and not q.reset, str(extra()))
    turn(0, 1)
    check('  turning E0 gives it up', extra()['confirm'] == 0)
    goto(UPDATE)
    click()
    click()
    q.run(300, sym)                                        # the audio is faded out and stopped first
    check('two clicks restart into the update mode, muted', q.reset and q.regs.get(BOOT_REQUEST) == 0x5a5a5a5a
          and q.regs.get(GPIO1, 0) >> 27 & 1 and not q.regs.get(GPIO2, 0) >> 5 & 1,
          str((q.reset, extra(), st()['screen'], hex(q.regs.get(BOOT_REQUEST, 0)), q.regs.get(GPIO1, 0) >> 27 & 1,
               q.regs.get(GPIO2, 0) >> 5 & 1)))


def tempo(image, sym, check, png):
    """the tempo of the preset: GLOBAL > TEMPO, taps, the sync switches and a footswitch with no block"""
    def start(store=None):
        p = Pedal(image, store=store)
        p.audio = False
        p.replace_clocks(sym)
        p.run(1500, sym)
        return p

    q = start()

    def st():
        return state(q, sym)

    def bpm():
        return u32(bytes(q.uc.mem_read(sym['gp_state'] + 240, 4)), 0)

    def beats():
        return set(struct.unpack('<48I', bytes(q.uc.mem_read(sym['beat_ms'], 192)))[0::4])

    def knob(block, i):
        return struct.unpack('<f', bytes(q.uc.mem_read(sym['knobs'] + 60 * block + 4 * i, 4)))[0]

    def turn(e, detents):
        for _ in range(abs(detents)):
            q.enc[e] += 4 if detents > 0 else -4
            q.run(60, sym)

    def press(keys=(), bit=None, wait=100):
        if bit is None:
            q.keys = set(keys)
        else:
            q.shift_down = 1 << bit
        q.run(100, sym)
        q.keys, q.shift_down = set(), 0
        q.run(wait, sym)

    def goto(focus):
        for _ in range(40):
            if st()['focus'] == focus:
                return
            turn(0, 1)
        raise SystemExit('focus %d not reached: %s' % (focus, st()))

    def look(name):
        if png:
            q.screen.save(png.replace('.png', '-%s.png' % name))

    def open_global():
        press(bit=2)                                        # the GLOBAL key
        goto(1)                                             # TEMPO

    check('tempo: 120 BPM, a beat of 500 ms for every module', bpm() == 120 and beats() == {500},
          str((bpm(), beats())))
    open_global()
    turn(1, -30)
    check('  E1 on TEMPO sets it, and the beat follows', bpm() == 90 and beats() == {666} and st()['changed'] == 1,
          str((bpm(), beats(), st())))
    look('tempo')
    for _ in range(4):
        press((PARA,), wait=500)                            # a tap every 600 ms
    check('  E0 clicked every 600 ms: 100 BPM', abs(int(bpm()) - 100) <= 3 and beats() == {60000 // bpm()},
          str((bpm(), beats())))
    q.run(2500, sym)
    was = bpm()
    press((PARA,), wait=500)
    check('  one click after a pause changes nothing', bpm() == was, str((bpm(), was)))
    press(bit=2)

    # the delay with its Sync on: the time is a division
    press(bit=EDIT)
    goto(START_CHAIN.index(DLY))                            # the DLY's place
    press((PARA,))
    goto(14)                                                # EDIT ^
    press((PARA,))
    check('  Pure: Time 500 ms, Sync off', st()['screen'] == FULL_SCREEN and (knob(DLY, 1), knob(DLY, 3)) == (500, 0),
          str((st(), knob(DLY, 1), knob(DLY, 3))))
    goto(2)                                                 # the second row: Sync, Trail
    turn(1, 1)
    check('  Sync on: the Time becomes a quarter note', (knob(DLY, 1), knob(DLY, 3)) == (4, 1),
          str((knob(DLY, 1), knob(DLY, 3))))
    goto(1)
    turn(2, 3)
    check('  and E2 walks the divisions, to 1/8', knob(DLY, 1) == 7, str(knob(DLY, 1)))
    turn(2, 20)
    check('  no further than 1/16', knob(DLY, 1) == 10, str(knob(DLY, 1)))
    turn(2, -3)
    look('sync')
    press(bit=BACK)
    press(bit=BACK)
    press(bit=SAVE)
    press(bit=SAVE)
    saved = bpm()
    q = start(q.store())
    check('saved with the preset: tempo and division are back after a power cycle',
          bpm() == saved and beats() == {60000 // saved} and (knob(DLY, 1), knob(DLY, 3)) == (7, 1)
          and not q.read_while_busy, str((bpm(), saved, knob(DLY, 1), knob(DLY, 3))))
    press(((GPIO3, 3),))                                    # the next preset: never saved
    check('  another preset has its own, 120', st()['preset'] == 1 and bpm() == 120 and beats() == {500},
          str((st()['preset'], bpm(), beats())))
    press(((GPIO3, 2),))
    check('  and back', st()['preset'] == 0 and bpm() == saved, str((st()['preset'], bpm())))

    # stomp mode: a footswitch with no block taps
    press(bit=EDIT)
    goto(START_CHAIN.index(DLY))
    press((PARA,))
    press(bit=BACK)                                         # to the block
    press(bit=BACK)
    goto(HOME_MENU)
    press((PARA,))
    goto(3)                                                 # CONTROLES
    press((PARA,))
    press(((GPIO3, 3),))                                    # takes the delay from footswitch B
    b_blocks = u32(bytes(q.uc.mem_read(sym['gp_state'] + 184, 4)), 0)
    check('  CONTROLES: footswitch B left with no block', st()['screen'] == CONTROLS_SCREEN and b_blocks == 0,
          str((st(), b_blocks)))
    press(bit=BACK)
    press(bit=BACK)
    q.keys = {PARA}                                         # E0 held on the home screen: the next mode, stomp
    q.run(800, sym)
    q.keys = set()
    q.run(200, sym)
    on = st()['on']
    q.run(2500, sym)
    for _ in range(3):
        press(((GPIO3, 3),), wait=300)                      # every 400 ms
    check('  in stomp mode it taps the tempo: every 400 ms, 150 BPM',
          st()['screen'] == 0 and abs(int(bpm()) - 150) <= 5 and st()['on'] == on, str((st(), bpm())))
    look('tap')


def outputs(image, sym, check):
    """SAÍDA of GLOBAL: output R mono, outputs without the cabinet"""
    import numpy as np

    def render(turns=(), cab_on=True, outside_r=False):
        """the chain's output for a fixed signal, after what GLOBAL > SAÍDA was told (encoder, detents)"""
        p = Pedal(image)
        p.audio = False
        p.replace_clocks(sym)
        p.run(1500, sym)

        def turn(e, n):
            for _ in range(abs(n)):
                p.enc[e] += 4 if n > 0 else -4
                p.run(60, sym)

        def press(keys=(), bit=None):
            if bit is None:
                p.keys = set(keys)
            else:
                p.shift_down = 1 << bit
            p.run(100, sym)
            p.keys, p.shift_down = set(), 0
            p.run(100, sym)

        press(bit=EDIT)                                     # the cabinet on (or left off), EQ and MOD after it on
        for place in ([CAB_PLACE] if cab_on else []) + [EQ_PLACE, MOD_PLACE]:
            while state(p, sym)['focus'] != place:
                turn(0, 1)
            press((PARA,))                                  # selects it
            turn(0, -1)                                     # E0 to ON
            press((PARA,))                                  # on
        on = state(p, sym)['on']
        press(bit=BACK)                                     # to the block
        press(bit=BACK)
        p.shift_down = 1 << 2                               # the GLOBAL key
        p.run(100, sym)
        p.shift_down = 0
        p.run(100, sym)
        for encoder, n in turns:
            turn(encoder, n)
        rng = np.random.default_rng(3)
        out = []
        for k in range(60):
            x = (rng.uniform(-0.05, 0.05, 64) * SCALE).astype(np.int64)
            words = []
            for i in range(384):
                w, f = i % 6, i // 6
                v = int(x[f]) if w == 0 else int(x[f] * 10.01) if w == 3 else 0
                if outside_r and w == 4:                    # something from outside, on the right only
                    v = int(x[f] // 2)
                words.append(v)
            out += p.audio_block(sym, words)
            if k % 8 == 7:
                p.run(10, sym)
        a = np.array(out[len(out) // 2:], float) / SCALE
        return a[0::2], a[1::2], on

    def same(a, b):
        return float(np.max(np.abs(a - b))) < 1e-6

    l, r, on = render()
    check('outputs: the cabinet, EQ and MOD on', on[CAB] == on[7] == on[MOD] == 1 and np.max(np.abs(l)) > 1e-3, str(on))
    dl, dr, _ = render(cab_on=False)
    nl, nr, _ = render(turns=((2, 1),))
    check('no cabinet on L: L as the chain without it', same(nl, dl) and not same(nl, l), str(np.max(np.abs(nl - dl))))
    check('  and R with it', not same(nr, dr) and np.max(np.abs(nr)) > 1e-3)
    ml, mr, _ = render(turns=((3, 1),))
    check('no cabinet on R: the other way round', same(mr, dr) and not same(ml, dl), str(np.max(np.abs(mr - dr))))
    bl, br, _ = render(turns=((2, 1), (3, 1)))
    check('no cabinet on both: the chain without it', same(bl, dl) and same(br, dr))
    sl, sr, _ = render(outside_r=True)
    check('output R stereo: the outside input on the right is only there', not same(sr, r) and same(sl, l))
    ol, orr, _ = render(turns=((1, 1),), outside_r=True)
    check('output R mono: a copy of L', same(ol, orr) and same(ol, sl))


def midi_update(image, sym, check):
    """the computer asks for the update mode over the MIDI port, with core.flash's own messages"""
    def boot():
        q = Pedal(image)
        q.audio = False
        q.replace_clocks(sym)
        q.run(700, sym)
        return q, emu_usb.Host(q, sym)

    def ask(host, model):
        q = host.p
        link = emu_usb.Link(host)
        synced = link.sync()
        opened = link.transact('open', flash.msg_open(), 0x1070)[1] == 0x1070
        blob = bytearray(image[:0x40])
        blob[0x0c:0x1c] = model.ljust(16, b'\0')
        link.write(flash.frames(link.seq, flash.msg_enter_update(bytes(blob))))
        acked = link.wait('ack', lambda s, p: s == link.seq, 1) is not None
        q.run(200, sym)
        return synced, opened, acked

    q, host = boot()
    q.uc.mem_write(sym['_usb_dry'], struct.pack('<i', 3))   # recording 1 / 2 are the guitar here: the checks below say so
    check('the USB controller is running', q.regs.get(emu_usb.USBCMD, 0) & 1)
    device, config, product = host.enumerate()
    check('enumerates as 84ef:0186 "GP-150", audio and MIDI (8-In 6-Out)', struct.unpack_from('<HH', device, 8) == (0x84ef, 0x186)
          and product == 'GP-150' and len(config) == 0x1c5, repr((device.hex(), product, len(config))))
    at, ends = 0, []
    while at < len(config):
        if config[at + 1] == 5:
            ends.append(config[at + 2])
        at += config[at] or len(config)
    check('  its descriptors add up, endpoints 0x81 and 0x01 (two alternates each), 0x03 and 0x83',
          at == len(config) and ends == [0x81, 0x81, 0x01, 0x01, 0x03, 0x83], str(ends))
    rate = host.clock_rate()
    check('  the audio clock source runs at 48 kHz', rate == 48000, str(rate))
    check('  the recording interface opens (alternate 2: 24 bits in 4 bytes, 8 channels)', host.set_interface(1, 2))
    packets = host.record(60)
    sizes = sorted({len(p) for p in packets})
    frames = sum(len(p) for p in packets) / 32 / max(1, len(packets))
    check('  the pedal streams whole 8-channel frames, 6 a microframe on average at 48 kHz',
          len(packets) >= 30 and all(n % 32 == 0 for n in sizes) and 5.5 <= frames <= 6.5, repr((len(packets), sizes, round(frames, 2))))
    words = struct.unpack('<%di' % (sum(len(p) for p in packets) // 4), b''.join(packets))
    rows = [words[i:i + 8] for i in range(0, len(words), 8)]
    sent = [r for r in rows if any(r)]
    check('  recording 7 / 8 (the loop\'s send) is the guitar, as on recording 1 / 2',
          len(sent) > 100 and all(r[6] == r[0] and r[7] == r[1] and r[0] == r[1] for r in sent) and any(r[6] for r in sent),
          repr((len(sent), sent[:1])))
    def rms(rows, ch):
        return (sum(r[ch] ** 2 for r in rows) / len(rows)) ** 0.5

    def rows_of(pk):
        w = struct.unpack('<%di' % (sum(len(x) for x in pk) // 4), b''.join(pk))
        return [w[i:i + 8] for i in range(0, len(w), 8)]
    alone = rows_of(host.record(60))
    check('  the playback interface opens (alternate 2, 6 channels)', host.set_interface(2, 2))
    tone = lambda n: (int(0.25 * 980586112 * math.sin(2 * math.pi * 1000 * n / 48000)),) * 2 + (0, 0) + \
        (int(0.25 * 980586112 * math.sin(2 * math.pi * 1000 * n / 48000)),) * 2     # playback 1 / 2 silent aside, 5 / 6 a tone
    host.stream(40, tone)                                   # the playback starts when its ring is 80 frames deep
    looped = rows_of(host.stream(60, tone))
    check('  with no USB Loop block in the chain the return (playback 5 / 6) is ignored: recording 3 / 4 do not follow the tone',
          rms(looped, 2) < 3 * max(1, rms(alone, 2)), repr((round(rms(alone, 2)), round(rms(looped, 2)))))
    check('  the send (recording 7 / 8) and the guitar (1 / 2) do not follow the return',
          abs(rms(looped, 6) - rms(alone, 6)) < 0.2 * rms(alone, 6) and rms(looped, 6) == rms(looped, 0),
          repr((round(rms(alone, 6)), round(rms(looped, 6)))))
    full = int(0.25 * 980586112)
    sine = lambda n: int(full * math.sin(2 * math.pi * 1000 * n / 48000))
    host.stream(40, lambda n: (0, 0, sine(n), 0, 0, 0))
    reamped = rows_of(host.stream(60, lambda n: (0, 0, sine(n), 0, 0, 0)))
    check('  re-amping: a tone on playback 3 goes into the effect with the guitar (recording 3 / 4 follow it)',
          rms(reamped, 2) > 1000 * max(1, rms(alone, 2)), repr((round(rms(alone, 2)), round(rms(reamped, 2)))))
    check('  and it is not the loop\'s send: recording 7 / 8 stay the guitar', rms(reamped, 6) == rms(reamped, 0)
          and rms(reamped, 6) < 10 * max(1, rms(alone, 6)), repr((round(rms(alone, 6)), round(rms(reamped, 6)))))
    # the USB Loop block in the chain (the AMP menu's model): the send is the chain up to it, the return takes its place
    chain = get_order(q, sym)
    if 11 not in chain:
        set_path(q, sym, chain[:11] + [11])
    q.uc.mem_write(sym['is_loop'] + 11, b'\x01')
    q.uc.mem_write(sym['enabled'] + 11, b'\x01')
    q.uc.mem_write(sym['knobs'] + 11 * 60, struct.pack('<f', 100.0))
    host.stream(40, lambda n: (0, 0, 0, 0, sine(n), sine(n)))
    placed = rows_of(host.stream(60, lambda n: (0, 0, 0, 0, sine(n), sine(n))))
    check('  the USB Loop block in the chain: the return (playback 5 / 6) comes out at its place, at the tone\'s level',
          0.7 * full / 2 ** 0.5 < rms(placed, 2) < 1.3 * full / 2 ** 0.5, repr((round(rms(placed, 2)), round(full / 2 ** 0.5))))
    check('  its send (recording 7 / 8) is the chain up to it, not the guitar, and does not carry the return',
          rms(placed, 6) < 0.2 * full and rms(placed, 6) != rms(placed, 0), repr((round(rms(placed, 6)), round(rms(placed, 0)))))
    q.uc.mem_write(sym['is_loop'] + 11, b'\x00')
    q.uc.mem_write(sym['enabled'] + 11, b'\x00')
    r = ask(host, b'GP-180')
    check('an update request for another model is acknowledged and ignored', r == (True, True, True) and not q.reset, str(r))
    host.send(bytes.fromhex('f07f000000000000f7'))
    host.send(b'\xf0' + bytes(400) + b'\xf7')
    r = ask(host, b'GP-150')
    check('after junk, "enter update" for a GP-150 restarts into the update mode', r == (True, True, True) and q.reset
          and q.regs.get(BOOT_REQUEST) == 0x5a5a5a5a, str(r))
    check('  muted first, as by A + B', q.regs.get(GPIO1, 0) >> 27 & 1 and not q.regs.get(GPIO2, 0) >> 5 & 1)


def usb_full_speed(image, sym, check):
    """a host without high speed (the ESP32-S3 bridge): MIDI-only configuration, 64-byte bulk, and the MIDI port works"""
    q = Pedal(image)
    q.audio = False
    q.replace_clocks(sym)
    q.run(700, sym)
    host = emu_usb.Host(q, sym)
    q.usb.speed = 0
    device, config, product = host.enumerate()
    at, ends, ifaces = 0, [], []
    while at < len(config):
        if config[at + 1] == 5:
            ends.append((config[at + 2], struct.unpack_from('<H', config, at + 4)[0]))
        if config[at + 1] == 4:
            ifaces.append(config[at + 2])
        at += config[at] or len(config)
    check('full speed: the MIDI-only configuration, interfaces 0 (control) and 1 (MIDI), bulk 0x03 / 0x83 of 64 bytes',
          product == 'GP-150' and len(config) == 0x65 and at == len(config) and ifaces == [0, 1]
          and ends == [(0x03, 64), (0x83, 64)], repr((product, len(config), ifaces, ends)))
    check('  and no audio: setting an audio alternate is refused', not host.set_interface(1, 1))
    link = emu_usb.Link(host)
    synced = link.sync()
    opened = link.transact('open', flash.msg_open(), 0x1070)[1] == 0x1070
    check('  the editor\'s protocol answers over it', synced and opened, repr((synced, opened)))


def midi_presets(image, sym, check):
    """presets of the original arrive over MIDI (utils/presets.py), are saved and, the current one, loaded"""
    def synthetic(name, order, slots):
        d = bytearray(presets.SIZE)
        struct.pack_into('<I', d, 0, presets.MAGIC)
        struct.pack_into('<HH', d, 0x24, 97, 50)
        d[0x2c:0x2c + len(name)] = name
        d[0x78:0x84] = bytes(order)
        for b in range(12):
            on, effect, knobs = slots.get(b, (0, presets.NONE, ()))
            struct.pack_into('<II%df' % len(knobs), d, 0x84 + 0x44 * b, on, effect, *knobs)
        return bytes(d)

    fw = htfw.Firmware(image)
    lib = library.Library(fw.data('d'))
    drv = lib.menus[2][3].id
    cab_id = struct.unpack_from('<I', fw.data('e'), cab.TABLE + cab.REC * 4 + 4)[0]
    order = [5, 2, 0, 1, 3, 4, 6, 7, 8, 9, 10, 11]
    one = synthetic(b'Da Suite', order, {2: (1, drv, (11.0, 22.0, 33.0)), 6: (1, cab_id, (0, 50, 0, 0, 0, 19, 20001)),
                                         4: (1, 0x0f000001, ())})

    q = Pedal(image)
    q.audio = False
    q.replace_clocks(sym)
    q.run(1500, sym)
    host = emu_usb.Host(q, sym)
    host.enumerate()
    link = emu_usb.Link(host)
    link.sync()
    lib = presets.Library(image)
    record, lost = presets.convert(one, lib)
    presets.send(link, 0, record)
    q.run(300, sym)
    st = state(q, sym)
    knobs = struct.unpack('<3f', bytes(q.uc.mem_read(sym['knobs'] + 2 * 60, 12)))
    check('a converted .prst sent over MIDI into preset 01 is written to the preset store', q.store() != b'\xff' * len(q.store()))
    check('  and loaded: its chain, its blocks on, its knobs', list(st['chain']) == order and st['on'][2] and st['on'][6]
          and knobs == (11.0, 22.0, 33.0), repr((st['chain'], st['on'], knobs)))
    check('  an effect with no model here arrives off and is reported', lost == ['AMP'] and not st['on'][4], str(lost))
    check('  nothing was read from the flash while it was busy', not q.read_while_busy, str(q.read_while_busy[:3]))
    kept, refused = q.store(), []
    for bad in (record[:-5], b'\0\0' + record[2:]):           # cut in a chunk; another magic
        try:
            presets.send(link, 1, bad)
        except RuntimeError:
            refused.append(True)
    check('  a record cut short or with another magic is refused, nothing written', len(refused) == 2
          and q.store() == kept)
    folder = paths.PRESETS
    files = sorted(glob.glob(os.path.join(folder, '*.prst')))
    if files:
        reports = []
        for f, n in zip(files, presets.places(files)):
            record, lost = presets.convert(presets.read(f), lib)
            presets.send(link, n, record)
            reports.append(lost)
        q.run(300, sym)
        check('the %d presets of the backup folder are all taken' % len(files), len(reports) == len(files),
              str({os.path.basename(f)[:3]: r for f, r in zip(files, reports) if r}))


def user_slots(image, sym, check):
    """a cabinet response and a NAM capture sent over MIDI (tools/gp150/slots.py) are kept and play"""
    q = Pedal(image)
    q.replace_clocks(sym)
    q.run(1500, sym)
    host = emu_usb.Host(q, sym)
    host.enumerate()
    host.set_interface(1, 2)
    link = emu_usb.Link(host)
    link.sync()

    def ask(payload):
        body = struct.pack('<HHHH', 0x5756, 0x20, 0x20, 2) + payload
        a = link.transact('slot', flash.message(body), 0x20, timeout=10.0, tries=1)[2]
        return a[4], a[8:]

    def rms():
        w = host.record(40)
        x = struct.unpack('<%di' % (sum(len(a) for a in w) // 4), b''.join(w))
        return (sum(v * v for v in x[2::8]) / max(1, len(x) // 8)) ** 0.5

    def only(menu):
        q.call_args(sym['gp_fx_assign'], (0, menu))
        q.call_args(sym['gp_fx_enable'], (0, 1))
        set_path(q, sym, [0])
        q.uc.mem_write(sym['running'], struct.pack('<i', 1))

    def of_slot(op, slot, data=b'', name=b''):
        out = struct.pack('<BBH', slot, op, len(data))
        return ask(out + name.ljust(16, b'\0') + data if op == 1 else out)

    ir = struct.pack('<2048i', *([8388607 // 4] + [0] * 2047))         # one tap: the input at a quarter
    ok = of_slot(1, 0, ir, b'Quarter')[0]
    status, header = of_slot(2, 0)
    check('slots: a response written over MIDI reads back with its name', ok == 0 and status == 0
          and header[12:19] == b'Quarter', repr((ok, status, header[:20])))
    rng = random.Random(1)
    weights = struct.pack('<1871f', *(rng.uniform(-0.12, 0.12) for _ in range(1871)))
    capture = struct.pack('<IHHffII', 0x324D414E, 1, 1871, -18.0, 48000.0, zlib.crc32(weights), 0).ljust(0x88, b'\0') + weights
    check('  and a capture', of_slot(1, 20, capture, b'Random')[0] == 0)
    q.run(100, sym)

    only(0xffffffff)
    host.record(150)
    dry = rms()
    only(3)
    host.record(150)
    nam = rms()
    loaded = q.uc.mem_read(sym['is_nam'], 1)[0]
    check('  the NS block runs the capture', loaded == 1 and 0 < nam < 2 ** 29 and abs(nam - dry) > 0.02 * dry,
          repr((loaded, round(dry), round(nam))))
    check('  an erased slot is empty', of_slot(0, 20)[0] == 0 and of_slot(2, 20)[0] == 1)
    q.run(100, sym)
    check('  and its block lets the signal through', q.uc.mem_read(sym['is_nam'], 1)[0] == 0)
    check('  nothing was read from the flash while it was busy', not q.read_while_busy, str(q.read_while_busy[:3]))


def looper(image, sym, check):
    """the looper: on its screen the footswitches record, play and stop; B held erases (ui/gp150/gp_looper.h)"""
    q = Pedal(image)
    q.replace_clocks(sym)
    q.run(1500, sym)
    host = emu_usb.Host(q, sym)
    host.enumerate()
    host.set_interface(1, 2)
    q.uc.mem_write(sym['gp_state'], struct.pack('<i', 14))             # GP_LOOPER
    q.uc.mem_write(sym['running'], struct.pack('<i', 1))

    def lp():                   # struct lp: cmd, armed, undo_req, auto_rec, state
        return q.uc.mem_read(sym['lp'] + 4, 1)[0]

    def play(blocks=60):
        host.record(blocks)

    def press(pin):
        q.keys = {(GPIO3, pin)}
        play()
        q.keys = set()
        play()

    play()
    press(2)
    rec = lp()
    press(2)
    playing = lp()
    check('looper: A records from empty, then plays', (rec, playing) == (4, 3), repr((rec, playing)))
    press(2)
    dub = lp()
    press(3)
    stopped = lp()
    check('  A again overdubs, B stops', (dub, stopped) == (5, 1), repr((dub, stopped)))
    q.keys = {(GPIO3, 3)}
    play(1100)
    q.keys = set()
    play()
    check('  B held erases', lp() == 0, str(lp()))
    check('  and nothing else happened: still its screen', state(q, sym)['screen'] == 14, str(state(q, sym)['screen']))


def midi_control(image, sym, check):
    """control and program changes over USB: their fixed meanings, and the preset's links (gp_midi.h) over them"""
    q = Pedal(image)
    q.audio = False
    q.replace_clocks(sym)
    q.run(1500, sym)
    host = emu_usb.Host(q, sym)
    host.enumerate()
    st = state(q, sym)
    chain = [b for b in st['chain'] if b >= 0 and b != NS]
    host.channel(0xb0, 43, 0)
    off = state(q, sym)['on'][chain[0]]
    host.channel(0xb3, 43, 127)
    check('CC 43 over USB: the first block off and on again, on any channel', off == 0 and state(q, sym)['on'][chain[0]] == 1)
    host.channel(0xc0, 1)
    check('a program change 1 loads preset 02', state(q, sym)['preset'] == 1, str(state(q, sym)['preset']))
    host.channel(0xb0, 24, 127)
    check('CC 24: the preset before', state(q, sym)['preset'] == 0, str(state(q, sym)['preset']))

    def knob(block, n):
        return struct.unpack('<f', bytes(q.uc.mem_read(sym['knobs'] + 60 * block + 4 * n, 4)))[0]

    def link(cc, action, block, arg, lo=0.0, hi=0.0):
        return struct.pack('<4Bb3Bff', 0x80 + cc, 7, 0, action, block, arg, 0, 0, lo, hi)

    links = link(80, 3, DST, 0, 10.0, 90.0) + link(43, 2, DST, 0)      # CA_PARAM; CA_BLOCK over a fixed meaning
    q.uc.mem_write(sym['gp_links_preset'], struct.pack('<i', 2) + links)
    host.channel(0xb0, 80, 127)
    top = knob(DST, 0)
    host.channel(0xb0, 80, 0)
    check('a parameter link follows its CC from one end of its range to the other', (top, knob(DST, 0)) == (90.0, 10.0),
          repr((top, knob(DST, 0))))
    before = state(q, sym)['on']
    host.channel(0xb0, 43, 0)
    after = state(q, sym)['on']
    check('a linked CC does what its link says, not its fixed meaning', after[DST] == 0
          and [a for i, a in enumerate(after) if i != DST] == [b for i, b in enumerate(before) if i != DST],
          repr((before, after)))
    host.channel(0xb0, 43, 127)
    check('  and the block back on', state(q, sym)['on'][DST] == 1)


def size_of(path, name):
    """the size of a symbol of the ELF"""
    with open(path, 'rb') as f:
        e = f.read()
    shoff = u32(e, 32)
    shnum, = struct.unpack_from('<H', e, 48)
    secs = [struct.unpack_from('<10I', e, shoff + 40 * i) for i in range(shnum)]
    for s in (s for s in secs if s[1] == 2):
        names = secs[s[6]][4]
        for j in range(s[5] // 16):
            nm, _value, size, _info = struct.unpack_from('<IIIB', e, s[4] + 16 * j)
            if e[names + nm:e.index(b'\0', names + nm)].decode() == name:
                return size


def jack(image, elf, sym, check):
    """the EXP / FS jack in its three modes: footswitches, expression pedal, MIDI IN"""
    def boot(mode):
        q = Pedal(image)
        q.audio = False
        q.replace_clocks(sym)
        q.run(1500, sym)
        q.uc.mem_write(sym['gp_state'] + q.jack_at, struct.pack('<i', mode))
        q.call_args(sym['gp_jack'], (mode,))
        q.run(200, sym)
        return q

    CK_EXP2 = 14                                           # fw/preset_format.h
    Pedal.jack_at = size_of(elf, 'gp_state') - 4           # gp_state.jack is the last field
    q = boot(0)
    check('jack as footswitches: the switch of the jack as the original leaves it', q.regs.get(GPIO2, 0) >> 22 & 1)
    for pin, preset in ((20, 1), (19, 0)):
        q.keys = {(GPIO1, pin)}
        q.run(100, sym)
        q.keys = set()
        q.run(100, sym)
        check('  external footswitch on GPIO1.%d with no link: preset %02d' % (pin, preset + 1),
              state(q, sym)['preset'] == preset, str(state(q, sym)['preset']))

    def link(key, action, block, arg, lo=0.0, hi=0.0):
        head = struct.pack('<4Bb3B', key, 7, 0, action, block, arg, 0, 0)
        return head + struct.pack('<ff', lo, hi)

    def knob(n):
        return struct.unpack('<f', bytes(q.uc.mem_read(sym['knobs'] + 60 * DST + 4 * n, 4)))[0]

    q = boot(1)
    check('jack as expression: GPIO2.22 low', not q.regs.get(GPIO2, 0) >> 22 & 1)
    q.uc.mem_write(sym['gp_links_preset'], struct.pack('<i', 1) + link(CK_EXP2, 3, DST, 0, 0.0, 100.0))
    seen = []
    for raw in (4095, 0, 4095, 2048):
        q.pedal = raw
        q.run(600, sym)
        seen.append(knob(0))
    check('  the pedal moves its parameter from end to end', seen[0] == 100.0 and seen[1] == 0.0 and seen[2] == 100.0
          and 45.0 <= seen[3] <= 55.0, str(seen))
    q = boot(2)
    check('jack as MIDI IN: the switch back, the port receiving', q.regs.get(GPIO2, 0) >> 22 & 1
          and q.regs.get(0x40184018, 0) >> 18 & 1)
    for chunk in (b'\xc0\x01',):
        q.uart = list(chunk)
        q.call(sym['lpuart1_irq'])
        q.run(100, sym)
    check('  a program change from the jack loads preset 02', state(q, sym)['preset'] == 1, str(state(q, sym)['preset']))


def battery(image, elf, sym, check):
    """the battery voltage from its ADC channel"""
    q = Pedal(image)
    q.audio = False
    q.replace_clocks(sym)
    q.battery = 2469                                       # 3.90 V at the pack
    q.run(5000, sym)
    at = sym['gp_status'] + size_of(elf, 'gp_status') - 8  # battery_mv, charging: the last two
    mv = struct.unpack('<i', bytes(q.uc.mem_read(at, 4)))[0]
    check('battery: ADC1 channel 14 read as millivolts', 3880 <= mv <= 3920, str(mv))


def equalizer(image, elf, sym, check):
    """the global EQ after the chain: off it changes nothing, its level halves the output"""
    q = Pedal(image)
    q.replace_clocks(sym)
    q.run(3000, sym)

    def put(on, k, v):
        q.uc.mem_write(sym['gp_eq'], struct.pack('<i', on))
        q.uc.mem_write(sym['gp_eq'] + 4 + 4 * k, struct.pack('<f', v))
    p = struct.unpack('<i31f', bytes(q.uc.mem_read(sym['gp_eq'], size_of(elf, 'gp_eq'))))
    check('global EQ: off at the factory, its level at 50', p[0] == 0 and p[31] == 50.0, str(p[:2] + p[-1:]))
    host = emu_usb.Host(q, sym)
    host.enumerate()
    host.set_interface(1, 2)

    def rms():
        w = host.record(40)
        x = struct.unpack('<%di' % (sum(len(a) for a in w) // 4), b''.join(w))
        return (sum(v * v for v in x[2::8]) / max(1, len(x) // 8)) ** 0.5

    host.record(60)
    flat = rms()
    put(1, 30, 25.0)                                       # on, level 25: half
    host.record(150)
    half = rms()
    check('  on, at level 25 the chain\'s output (recording 3) is halved', flat > 1000 and 0.4 < half / flat < 0.6,
          repr((round(flat), round(half))))


def suite(image, sym, check):
    """the original's editor protocol (docs/gp150/suite_protocol.md)"""
    q = Pedal(image)
    q.audio = False
    q.replace_clocks(sym)
    q.run(1500, sym)
    host = emu_usb.Host(q, sym)
    host.enumerate()
    lib = library.Library(htfw.Firmware(image).data('d'))
    count = [0]

    def ask(op, tag, data=b'', wait=500):
        """one message -> (acknowledged, {tag: the last object of that tag})"""
        count[0] = count[0] % 127 + 1
        if tag:
            body = struct.pack('<BBHHH', op, tag >> 12, tag, tag, len(data) + 4) + data
            for f in flash.frames(count[0], flash.message(body)):
                host.send(f)
        for _ in range(wait // 20):
            host.receive()
            q.run(20, sym)
        acked, objects, parts = False, {}, b''
        while 0xf7 in host.rx:
            end = host.rx.index(0xf7) + 1
            f = flash.parse_frame(bytes(host.rx[:end]))
            del host.rx[:end]
            if not f['total']:
                acked |= f['seq'] == count[0]
                continue
            parts = parts * (f['off'] > 0) + f['data']
            if len(parts) == f['total']:
                if parts[1] != flash.crc8(parts[4:]):
                    raise SystemExit('suite: an object with a bad CRC')
                objects[struct.unpack_from('<H', parts, 6)[0]] = parts[12:]
        return acked, objects

    READ, WRITE, AMP, DLY = 3, 0, 4, 9
    acked, got = ask(READ, 0x1010)
    names = [got[0x1010][20 * n + 4:20 * n + 16].split(b'\0')[0] for n in range(200)] if 0x1010 in got else []
    check('suite: the list of 200 presets', acked and names[:2] == [b'Drive', b'Chorus'], str(names[:3]))
    acked, got = ask(READ, 0x3011, b'\xff\xff\x01')
    check('suite: the preset in use', acked and len(got.get(0x3011, b'')) == 1124 and got[0x3011][:4] == bytes(4),
          str({hex(t): len(o) for t, o in got.items()}))
    acked, got = ask(READ, 0x3011, b'\x01\0\0')
    check('suite: another preset chosen, and told whole', state(q, sym)['preset'] == 1
          and got.get(0x3011, b'')[:4] == b'\1\0\0\0')

    dear = max((e for e in lib.menus[AMP] if e.name != 'None'), key=lambda e: e.cost)
    ask(WRITE, 0x3032, struct.pack('<II', dear.id, AMP))
    acked, got = ask(WRITE, 0x3033, struct.pack('>I', dear.id) + struct.pack('<fBBH', 41.0, AMP, 0, 0))
    knob = struct.unpack('<f', bytes(q.uc.mem_read(sym['knobs'] + 60 * AMP, 4)))[0]
    check('suite: a model and one of its values', acked and knob == 41.0 and state(q, sym)['changed'] == 1, str(knob))
    _, got = ask(WRITE, 0x3033, struct.pack('>I', dear.id ^ 1) + struct.pack('<fBBH', 7.0, AMP, 0, 0))
    knob = struct.unpack('<f', bytes(q.uc.mem_read(sym['knobs'] + 60 * AMP, 4)))[0]
    check('suite: a value for an effect that is not loaded changes nothing', knob == 41.0, str(knob))
    refused = []
    for m in (AMP, 0, 1, 2, 5, 6, 7, 8, DLY, 10):
        _, got = ask(WRITE, 0x3031, bytes([m, 1, 0, 0]), 200)
        on = state(q, sym)['on'][m]
        told = got.get(0x3031, b'')[:2] == bytes([m, 0])
        if told == bool(on):
            refused = None
            break
        refused.append(told)
    check('suite: on; a block past the DSP stays off, and that is told', refused is not None and not refused[0],
          str(refused))

    q.shift_down = 0
    _, before = ask(READ, 0x3011, b'\xff\xff\x01')
    q.enc[1] += 4 * 3                                       # E1 on the home screen: the first value of the block
    _, got = ask(READ, 0, wait=700)
    check('suite: a knob turned on the pedal is told', 0x3033 in got, str([hex(t) for t in got]))

    order = [0, 5, 1, 2, 3, 4, 6, 7, 8, 10, 9, 11]
    ask(WRITE, 0x3034, bytes(order))
    chain = [b for b in state(q, sym)['chain'] if b >= 0]
    check('suite: the chain in another order', chain == [b for b in order if b != NS], str(chain))
    _, got = ask(WRITE, 0x1020, struct.pack('<I16s', 3, b'Saved by it'), 900)
    st = state(q, sym)
    check('suite: saved under a name, as preset 4', st['preset'] == 3 and st['changed'] == 0
          and got.get(0x3070) == bytes(4) and b'Saved by it' in q.store())
    ask(WRITE, 0x3031, b'\xff\1\0\0')
    ask(WRITE, 0x3034, bytes(12))
    ask(WRITE, 0x3033, struct.pack('>I', dear.id) + struct.pack('<fBBH', float('nan'), AMP, 0, 0))
    ask(READ, 0x3011, b'\xf0\0\1')
    now = state(q, sym)
    check('suite: nonsense changes nothing', not q.reset and now['chain'] == st['chain'] and now['on'] == st['on']
          and not now['changed'])


def first_of(lists, block):
    return next(i for i, e in enumerate(lists[block]) if e.id == FIRST[block])


def pairs(writes, base):
    return [(a, v) for a, _s, v, _pc in writes if base <= a < base + 0x4000]


def tcd(writes, ch):
    regs = {}
    for a, size, v, _pc in writes:
        if TCD + 32 * ch <= a < TCD + 32 * ch + 32:
            regs[a - TCD - 32 * ch] = v & ((1 << 8 * size) - 1)
    return regs


def main(image_path, elf, trace_path, trace2_path, png=None):
    with open(image_path, 'rb') as f:
        image = f.read()
    with open(trace_path, 'rb') as f:
        orig = pickle.load(f)
    with open(trace2_path, 'rb') as f:
        orig2 = pickle.load(f)
    sym = symbols(elf)
    sym['_usb_dry'] = sym['gp_state'] + size_of(elf, 'gp_state') - 8    # the field before the last (the jack)
    failures = []

    def check(name, ok, detail=''):
        print('%-4s %s %s' % ('ok' if ok else 'FAIL', name, detail))
        if not ok:
            failures.append(name)

    def boot(absent=0x13):
        p = Pedal(image, absent)
        p.replace_clocks(sym)
        p.run(600, sym)
        return p

    from_sdram = []
    p = Pedal(image)
    p.replace_clocks(sym)
    once = sym['gp_ui_create']
    p.uc.hook_add(UC_HOOK_CODE, lambda *a: from_sdram.append(1), begin=once, end=once)
    p.run(600, sym)
    b = htfw.Firmware(image).data('b')
    at, size, dest = struct.unpack_from('<III', b, 0x1c)
    check('SDRAM image as the bootloader copies it, no larger than the original\'s 0x4c7771',
          dest == 0x80000000 and 0 < size <= 0x4c7771 and b[at - 0x38000:at - 0x38000 + size] == elf_segment(elf, dest),
          '(%d bytes)' % size)
    check('the screen code runs from it', once >= 0x80000000 and bool(from_sdram), '(gp_ui_create at %#x)' % once)
    check('whole screen drawn by DMA channel 7 before the display goes on',
          p.painted >= 320 * 240 and p.transfers >= 5, '(%d pixels, %d transfers)' % (p.painted, p.transfers))
    check('every strip cleaned from the D-cache before its DMA', p.dirty == 0, '(%d lines not cleaned)' % p.dirty)
    first = p.writes[0]
    check('update request is the first thing written', (first[0], first[2]) == (BOOT_REQUEST, 0x5a5a5a5a))
    check('no reset during 600 ms', not p.reset)
    check('nothing written to the flash at start-up', not p.flash_ops, str(p.flash_ops[:3]))
    check('pin mux as the original', pairs(p.writes, 0x401f8000) == pairs(orig, 0x401f8000))
    check('XBARA1 selects end as the original', dict(pairs(p.writes, XBARA1)) == dict(pairs(orig, XBARA1)))
    decoders = [(a, v) for a, v in pairs(p.writes, ENC1)]
    for n in range(4):
        base = ENC1 + 0x4000 * n
        if pairs(p.writes, base) != pairs(orig, base):
            decoders = None
    check('ENC1-4 set up as the original', bool(decoders))
    def codec(writes):
        return [t for t in decode(writes) if len(t) == 3]
    volume = [0x10, 0x14, 0xbf]                            # ours, after the original's: the DAC volume at 0 dB
    check('codec writes as the original, converter at 0x10', codec(p.writes) == codec(orig) + [volume],
          '(%d of %d)' % (len(codec(p.writes)), len(codec(orig))))
    p2 = boot(absent=0x10)
    check('codec writes as the original, converter at 0x13', codec(p2.writes) == codec(orig2) + [volume],
          '(%d of %d)' % (len(codec(p2.writes)), len(codec(orig2))))
    sai_m = dict(pairs(p.writes, 0x40384000))
    sai_o = dict(pairs(orig, 0x40384000))
    diff = {hex(a): (hex(sai_o.get(a, 0)), hex(sai_m.get(a, 0))) for a in set(sai_m) | set(sai_o)
            if sai_m.get(a) != sai_o.get(a) and a != 0x40384008}
    check('SAI1 registers end as the original (TX control aside)', not diff, str(diff or ''))
    for ch, skip in ((10, {0x10}), (26, {0x00})):          # buffer addresses differ
        m, o = tcd(p.writes, ch), tcd(orig, ch)
        diff = {hex(k): (hex(o.get(k, 0)), hex(m.get(k, 0))) for k in o if k not in skip and o[k] != m.get(k)}
        check('DMA channel %d descriptor as the original' % ch, not diff, str(diff or ''))
    levels = {g: p.regs.get(g, 0) for g in (GPIO1, GPIO2)}
    high = ((GPIO2, 13), (GPIO2, 22), (GPIO2, 7), (GPIO2, 1), (GPIO2, 23))
    check('power / mute outputs left high', all(levels[g] >> n & 1 for g, n in high))
    p.run(2500, sym)
    check('analog outputs released as the original (GPIO1.27 low, GPIO2.5 high)',
          not p.regs.get(GPIO1, 0) >> 27 & 1 and p.regs.get(GPIO2, 0) >> 5 & 1)
    p.detect = 0
    p.run(50, sym)
    check('GPIO1.22 low mutes them again', p.regs.get(GPIO1, 0) >> 27 & 1)
    p.detect = 1
    p.run(600, sym)
    check('and releases them when it is back', not p.regs.get(GPIO1, 0) >> 27 & 1)
    want = lcd_setup(orig)
    got = p.screen.sent[:len(want)]
    diff = [(hex(w[0]), w[1], g[1]) for w, g in zip(want, got) if w != g]
    check('screen set-up as the original (RAMCTRL byte order aside)',
          [c for c, _d in got] == [c for c, _d in want] and diff == [('0xb0', [0, 0xf8], [0, 0xf0])], str(diff))
    check('display on and backlight running',
          p.screen.on and p.regs.get(PWM2 + 0x180, 0) & 0x100
          and p.regs.get(PWM2 + 0x188, 0) & 0x100)
    colours = len(set(p.screen.pixels))                     # a draw format left out of LVGL paints nothing
    check('the home screen is drawn, not one flat colour', colours > 20, '(%d colours)' % colours)
    if png:
        p.screen.save(png)
        print('     screen saved to %s' % png)
    effects(image, sym, check, png)
    midi_update(image, sym, check)
    usb_full_speed(image, sym, check)
    midi_presets(image, sym, check)
    midi_control(image, sym, check)
    jack(image, elf, sym, check)
    battery(image, elf, sym, check)
    equalizer(image, elf, sym, check)
    user_slots(image, sym, check)
    looper(image, sym, check)
    suite(image, sym, check)
    scenes(image, sym, check, png)
    stomp_and_menu(image, sym, check, png)
    outputs(image, sym, check)
    tempo(image, sym, check, png)
    bluetooth(image, sym, check, png)

    p.keys = {(GPIO3, 2), (GPIO3, 3)}
    p.run(900, sym)
    check('A + B for 0.9 s does nothing yet', not p.reset)
    p.run(400, sym)
    check('A + B for 1 s restarts into the update mode', p.reset and p.regs.get(BOOT_REQUEST) == 0x5a5a5a5a)
    check('outputs muted before that restart: DAC volume off, raised pins low, GPIO1.27 high, GPIO2.5 low',
          decode(p.writes)[-1] == [0x10, 0x14, 0x00] and not any(p.regs.get(g, 0) >> n & 1 for g, n in high)
          and p.regs.get(GPIO1, 0) >> 27 & 1 and not p.regs.get(GPIO2, 0) >> 5 & 1)

    p = boot()
    p.call(sym['fault_entry'])
    check('a fault restarts into the update mode', p.reset and p.regs.get(BOOT_REQUEST) == 0x5a5a5a5a)

    p = boot()
    p.pc = STUB                                            # the main loop stops feeding the watchdog
    for _ in range(5000):
        p.cycles += MS
        p.call(sym['systick_handler'])
        if p.reset:
            break
    check('a hang restarts into the update mode', p.reset and p.regs.get(BOOT_REQUEST) == 0x5a5a5a5a)

    print('\n%s' % ('all checks passed' if not failures else '%d checks FAILED' % len(failures)))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main(*sys.argv[1:6]))
