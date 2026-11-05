"""Execute the IAR binary with modeled exception entry/return, never a probe."""

import argparse
import re
import struct
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

from capstone import Cs, CS_ARCH_ARM, CS_MODE_MCLASS, CS_MODE_THUMB
from unicorn import Uc, UC_ARCH_ARM, UC_HOOK_CODE, UC_HOOK_MEM_WRITE
from unicorn import UC_MODE_MCLASS, UC_MODE_THUMB
from unicorn.arm_const import (
    UC_CPU_ARM_CORTEX_M7,
    UC_ARM_REG_BASEPRI,
    UC_ARM_REG_CONTROL,
    UC_ARM_REG_FAULTMASK,
    UC_ARM_REG_IPSR,
    UC_ARM_REG_LR,
    UC_ARM_REG_MSP,
    UC_ARM_REG_PC,
    UC_ARM_REG_PRIMASK,
    UC_ARM_REG_PSP,
    UC_ARM_REG_R0,
    UC_ARM_REG_R1,
    UC_ARM_REG_R2,
    UC_ARM_REG_R3,
    UC_ARM_REG_R4,
    UC_ARM_REG_R5,
    UC_ARM_REG_R6,
    UC_ARM_REG_R7,
    UC_ARM_REG_R8,
    UC_ARM_REG_R9,
    UC_ARM_REG_R10,
    UC_ARM_REG_R11,
    UC_ARM_REG_R12,
    UC_ARM_REG_SP,
    UC_ARM_REG_XPSR,
)

ROOT = Path(__file__).resolve().parents[1]
REGS = [
    UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
    UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7,
    UC_ARM_REG_R8, UC_ARM_REG_R9, UC_ARM_REG_R10, UC_ARM_REG_R11,
    UC_ARM_REG_R12,
]
FLASH = 0x08000000
RAM = 0x20000000
ICSR = 0xE000ED04


class Elf:
    """Only the ELF32/little-endian layout produced by this IAR project."""

    def __init__(self, path):
        self.data = path.read_bytes()
        h = struct.unpack_from("<16sHHIIIIIHHHHHH", self.data)
        assert h[0][:6] == b"\x7fELF\x01\x01" and h[2] == 40, "Expected ELF32 Arm"
        self.entry, self.flags = h[4], h[7]
        self.sections = [
            struct.unpack_from("<10I", self.data, h[6] + i * h[11])
            for i in range(h[12])
        ]
        self.segments = [
            struct.unpack_from("<8I", self.data, h[5] + i * h[9])
            for i in range(h[10])
        ]
        self.symbols = {}
        self.markers = []
        for section in self.sections:
            if section[1] != 2:
                continue
            strings = self.section_bytes(self.sections[section[6]])
            for offset in range(section[4], section[4] + section[5], section[9]):
                name, value, size, info, _, index = struct.unpack_from(
                    "<IIIBBH", self.data, offset
                )
                name = strings[name:].split(b"\0", 1)[0].decode()
                if name and index:
                    self.symbols[name] = (value, size)
                if name.startswith(("$t", "$d", "$a")):
                    self.markers.append((value, name[1], index))
        self.decoder = Cs(CS_ARCH_ARM, CS_MODE_THUMB | CS_MODE_MCLASS)

    def section_bytes(self, section):
        return self.data[section[4]:section[4] + section[5]]

    def address(self, name):
        return self.symbols[name][0] & ~1

    def bytes_at(self, address, size):
        for segment in self.segments:
            if segment[0] == 1 and segment[2] <= address:
                offset = address - segment[2]
                if offset + size <= segment[4]:
                    return self.data[segment[1] + offset:segment[1] + offset + size]
        raise AssertionError(f"No loadable bytes at {address:#x}")

    def instructions(self, name):
        address = self.address(name)
        return list(self.decoder.disasm(
            self.bytes_at(address, self.symbols[name][1]), address
        ))


class Machine:
    """Unicorn executes instructions; this harness supplies NVIC stack semantics."""

    def __init__(self, elf, mutate=None, padded=False):
        self.elf = elf
        self.uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        self.uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M7)
        self.uc.mem_map(FLASH, 0x100000)
        self.uc.mem_map(RAM, 0x10000)
        self.uc.mem_map(0x40020000, 0x10000)
        self.uc.mem_map(0xE000E000, 0x2000)
        for segment in elf.segments:
            if segment[0] == 1 and segment[4]:
                self.uc.mem_write(
                    segment[2], elf.data[segment[1]:segment[1] + segment[4]]
                )
        self.write(0x40023800, 0x83)  # Reset HSI enabled/ready.
        self.write(0xE000ED14, 1 << 9)
        self.write(0xE000EF34, 0xC0000000)
        self.msp_top, reset = self.words(FLASH, 2)
        self.uc.reg_write(UC_ARM_REG_MSP, self.msp_top)
        self.uc.reg_write(UC_ARM_REG_SP, self.msp_top)
        self.uc.reg_write(UC_ARM_REG_XPSR, 1 << 24)
        self.pc = reset & ~1
        self.exception = 0
        self.pending = False
        self.event = None
        self.mutate = mutate
        self.padded = padded
        self.injected_padding = False
        self.snapshots = {}
        self.initial_frames = {}
        self.saved_count = 0
        self.returns = 0
        self.checks = [0, 0]
        self.minimum_handler_msp = self.msp_top
        self.maximum_saved_bytes = [0, 0]
        self.minimum_task_psp = [RAM + 1024, RAM + 2048]
        self.panic_address = next(
            i.address for i in elf.instructions("os_panic") if i.mnemonic == "nop"
        )
        self.uc.hook_add(UC_HOOK_MEM_WRITE, self.on_write)
        self.uc.hook_add(UC_HOOK_CODE, self.on_code)

    def words(self, address, count=1):
        return struct.unpack(f"<{count}I", self.uc.mem_read(address, count * 4))

    def write(self, address, *values):
        self.uc.mem_write(address, struct.pack(f"<{len(values)}I", *values))

    def task(self, task_id):
        return self.words(self.elf.address("os_tasks") + task_id * 48, 12)

    def current_id(self):
        current = self.words(self.elf.address("os_current_task"))[0]
        offset = current - self.elf.address("os_tasks")
        assert offset in (0, 48), "Current TCB must be one of the two static tasks"
        return offset // 48

    def stop(self, event):
        self.event = event
        self.uc.emu_stop()

    def on_write(self, uc, access, address, size, value, user):
        if address == ICSR:
            if value & (1 << 27):
                self.pending = False
            if value & (1 << 28):
                pc = uc.reg_read(UC_ARM_REG_PC)
                assert self.elf.address("os_yield") <= pc < self.elf.address("SVC_Handler")
                self.pending = True

    def on_code(self, uc, address, size, user):
        if self.exception:
            sp = uc.reg_read(UC_ARM_REG_SP)
            assert self.msp_top - 0x800 <= sp <= self.msp_top, "MSP overflow"
            self.minimum_handler_msp = min(self.minimum_handler_msp, sp)
        elif uc.reg_read(UC_ARM_REG_CONTROL) == 2:
            task_id = self.current_id()
            task = self.task(task_id)
            psp = uc.reg_read(UC_ARM_REG_PSP)
            assert task[1] + 32 <= psp <= task[2], "Task stack bounds"
            self.minimum_task_psp[task_id] = min(self.minimum_task_psp[task_id], psp)
        if address == self.panic_address:
            self.stop(("panic", self.words(self.elf.address("os_fault"))[0]))
        elif address == self.elf.address("os_port_start"):
            assert self.uc.mem_read(address, 2) == b"\0\xdf"
            self.stop(("enter", 11, address + 2))
        elif self.pending and self.exception == 0:
            assert uc.reg_read(UC_ARM_REG_CONTROL) == 2
            assert uc.reg_read(UC_ARM_REG_PRIMASK) == 0
            assert uc.reg_read(UC_ARM_REG_BASEPRI) == 0
            self.stop(("enter", 14, address))
        elif address in (
            self.elf.address("os_svc_exception_return"),
            self.elf.address("os_pendsv_exception_return"),
        ):
            self.stop(("return",))
        elif address == self.elf.address("os_svc_restore"):
            for task_id in range(2):
                task = self.task(task_id)
                assert task[1] == RAM + task_id * 1024
                assert task[2] == task[1] + 1024 and task[0] == task[2] - 64
                frame = self.words(task[0], 16)
                assert frame[:8] == tuple(task[4] + i for i in range(4, 12))
                assert frame[8] == self.elf.address("os_tasks") + task_id * 48
                assert frame[14] == self.elf.address(("task_a", "task_b")[task_id])
                assert frame[13] == self.elf.symbols["os_task_returned"][0]
                assert frame[15] == 1 << 24
                assert self.words(task[1], 8) == (0xDEADBEEF,) * 8
                self.initial_frames[task_id] = frame
        elif address == self.elf.address("os_pendsv_saved"):
            task_id = self.current_id()
            task = self.task(task_id)
            registers, lr, pc, xpsr, sp, padding = self.snapshots[task_id]
            saved = self.words(task[0], 16)
            assert saved[:8] == tuple(registers[4:12]), "Software r4-r11 save"
            assert saved[8:] == tuple(registers[:4] + [registers[12], lr, pc, xpsr])
            assert task[0] == sp - 64 - padding and task[0] % 8 == 0
            assert task[1] + 32 <= task[0] < task[2]
            self.maximum_saved_bytes[task_id] = max(
                self.maximum_saved_bytes[task_id], task[2] - task[0]
            )
            self.saved_count += 1
        elif address == self.elf.address("os_pendsv_restore"):
            assert uc.reg_read(UC_ARM_REG_R0) == self.task(self.current_id())[0]
            if self.mutate:
                self.mutate(self, "restore")
        elif address == self.elf.address("os_probe_after_yield"):
            task_id = self.current_id()
            if self.mutate is None:
                expected = tuple(self.task(task_id)[4] + i for i in range(4, 12))
                assert tuple(uc.reg_read(r) for r in REGS[4:12]) == expected
            self.checks[task_id] += 1
        elif address in (
            self.elf.address("os_start_first"), self.elf.address("os_select_next")
        ):
            assert uc.reg_read(UC_ARM_REG_SP) % 8 == 0, "AAPCS C-call alignment"
            assert uc.reg_read(UC_ARM_REG_IPSR) == self.exception

    def enter(self, exception, pc):
        uc = self.uc
        if exception == 14 and self.padded and not self.injected_padding:
            # A separate frame-alignment case, not a valid AAPCS task call site.
            uc.reg_write(UC_ARM_REG_PSP, uc.reg_read(UC_ARM_REG_PSP) - 4)
            self.injected_padding = True
        stack_register = UC_ARM_REG_MSP if exception == 11 else UC_ARM_REG_PSP
        sp = uc.reg_read(stack_register)
        padding = sp & 4
        registers = [uc.reg_read(r) for r in REGS]
        lr = uc.reg_read(UC_ARM_REG_LR)
        xpsr = (uc.reg_read(UC_ARM_REG_XPSR) & ~0x3FF) | (padding << 7)
        frame = registers[:4] + [registers[12], lr, pc, xpsr]
        self.write(sp - 32 - padding, *frame)
        if padding:
            self.write(sp - padding, 0)
        uc.reg_write(stack_register, sp - 32 - padding)
        if exception == 14:
            self.snapshots[self.current_id()] = (registers, lr, pc, xpsr, sp, padding)
        self.exception = exception
        self.pending = False
        self.write(ICSR, exception)
        uc.reg_write(UC_ARM_REG_IPSR, exception)
        uc.reg_write(UC_ARM_REG_SP, uc.reg_read(UC_ARM_REG_MSP))
        uc.reg_write(UC_ARM_REG_LR, 0xFFFFFFF9 if exception == 11 else 0xFFFFFFFD)
        self.pc = self.elf.address("SVC_Handler" if exception == 11 else "PendSV_Handler")
        if self.mutate:
            self.mutate(self, "enter")

    def exception_return(self):
        uc = self.uc
        assert uc.reg_read(UC_ARM_REG_LR) == 0xFFFFFFFD, "Basic Thread/PSP EXC_RETURN"
        assert uc.reg_read(UC_ARM_REG_MSP) == self.msp_top, "Balanced/reclaimed MSP"
        task_id = self.current_id()
        task = self.task(task_id)
        frame = self.words(task[0], 16)
        assert tuple(uc.reg_read(r) for r in REGS[4:12]) == frame[:8]
        assert uc.reg_read(UC_ARM_REG_PSP) == task[0] + 32
        assert frame[15] & (1 << 24), "Thumb bit"
        padding = 4 if frame[15] & (1 << 9) else 0
        control = uc.reg_read(UC_ARM_REG_CONTROL)
        assert control & 5 == 0, "Privileged Thread state with FPCA clear"
        uc.reg_write(UC_ARM_REG_IPSR, 0)
        # EXC_RETURN selects PSP; it does not change nPRIV or FPCA.
        uc.reg_write(UC_ARM_REG_CONTROL, control | 2)
        uc.reg_write(UC_ARM_REG_XPSR, frame[15] & ~(1 << 9))
        for register, value in zip(REGS[:4] + [REGS[12]], frame[8:13]):
            uc.reg_write(register, value)
        uc.reg_write(UC_ARM_REG_LR, frame[13])
        uc.reg_write(UC_ARM_REG_PSP, task[0] + 64 + padding)
        uc.reg_write(UC_ARM_REG_SP, task[0] + 64 + padding)
        if task_id in self.snapshots and self.mutate is None:
            registers, lr, pc, xpsr, sp, _ = self.snapshots[task_id]
            assert [uc.reg_read(r) for r in REGS] == registers, "r0-r12 restoration"
            assert uc.reg_read(UC_ARM_REG_LR) == lr and frame[14] == pc
            assert uc.reg_read(UC_ARM_REG_PSP) == sp, "Exact PSP restoration"
            assert uc.reg_read(UC_ARM_REG_XPSR) == xpsr & ~(1 << 9)
        self.pc = frame[14]
        self.exception = 0
        self.write(ICSR, 0)
        self.returns += 1

    def run(self, switches=512):
        for _ in range(switches * 2 + 8):
            self.event = None
            self.uc.emu_start(self.pc | 1, 0, count=200000)
            assert self.event is not None, "Firmware made no expected progress"
            if self.event[0] == "panic":
                return self.event[1]
            if self.event[0] == "enter":
                self.enter(*self.event[1:])
            else:
                self.exception_return()
                if self.saved_count >= switches:
                    return 0
        raise AssertionError("Exception-model step bound exceeded")


class ContextTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.elf = Elf(ARGS.binary)

    def test_board_only_cleans_an_enabled_dcache(self):
        for enabled in (False, True):
            with self.subTest(dcache_enabled=enabled):
                machine = Machine(self.elf)
                machine.write(0xE000ED14, (1 << 9) | ((1 << 16) if enabled else 0))
                # Exercise a small cache geometry: two sets, four ways.
                machine.write(0xE000ED80, (1 << 13) | (3 << 3) | 1)
                clean_writes = []

                def observe_clean(uc, access, address, size, value, user):
                    if address == 0xE000EF74:  # SCB DCCISW
                        self.assertTrue(
                            enabled,
                            "Startup cleaned a reset-disabled, uninitialized D-cache.",
                        )
                        self.assertEqual(machine.words(0xE000ED14)[0] & (1 << 16), 0)
                        clean_writes.append(value)

                machine.uc.hook_add(UC_HOOK_MEM_WRITE, observe_clean)
                self.assertEqual(machine.run(1), 0)
                expected = [
                    (cache_set << 5) | (way << 30)
                    for cache_set in (1, 0)
                    for way in (3, 2, 1, 0)
                ] if enabled else []
                self.assertEqual(clean_writes, expected)
                self.assertEqual(machine.words(0xE000ED14)[0] & 0x30000, 0)

    def test_image_and_integer_only_instructions(self):
        elf = self.elf
        self.assertEqual(elf.entry & ~1, elf.address("Reset_Handler"))
        self.assertFalse(elf.flags & 0x400, "Hard-float ABI must be absent")
        self.assertEqual(elf.symbols["os_task_stacks"][1], 2048)
        self.assertEqual(elf.symbols["os_tasks"][1], 96)
        self.assertEqual(elf.symbols["os_debug"][1], 64)
        self.assertEqual(elf.symbols["os_fault"][1], 36)
        self.assertEqual(elf.address("__vector_table"), FLASH)
        vectors = struct.unpack("<16I", elf.bytes_at(FLASH, 64))
        for index, name in ((1, "Reset_Handler"), (11, "SVC_Handler"), (14, "PendSV_Handler")):
            self.assertEqual(vectors[index], elf.symbols[name][0])
            self.assertEqual(vectors[index] & 1, 1)
        instructions = 0
        for index, section in enumerate(elf.sections):
            if not (section[2] & 4) or section[3] == FLASH:
                continue
            start, end = section[3], section[3] + section[5]
            markers = sorted((a, mode) for a, mode, s in elf.markers if s == index)
            points = [(start, "t")] + markers + [(end, "d")]
            for (a, mode), (b, _) in zip(points, points[1:]):
                if mode != "t" or b <= a:
                    continue
                decoded = list(elf.decoder.disasm(elf.bytes_at(a, b - a), a))
                self.assertEqual(
                    sum(i.size for i in decoded), b - a,
                    f"Undecoded executable bytes at {a:#x}",
                )
                for instruction in decoded:
                    self.assertFalse(instruction.mnemonic.startswith("v"), instruction)
                    instructions += 1
        self.assertGreater(instructions, 400)
        for name in elf.symbols:
            self.assertIsNone(re.match(r"__aeabi_[df]", name), name)
            self.assertNotIn(name, ("malloc", "calloc", "realloc", "free"))
        for directory in ("src", "kernel"):
            for path in (ROOT / directory).glob("*.[ch]"):
                source = re.sub(r"/\*.*?\*/|//[^\n]*", "", path.read_text(), flags=re.S)
                self.assertIsNone(re.search(r"\b(float|double)\b", source), str(path))
        for segment in elf.segments:
            if segment[0] == 1 and segment[5]:
                address, end = segment[2], segment[2] + segment[5]
                self.assertTrue(
                    FLASH <= address < end <= FLASH + 0x100000 or
                    RAM <= address < end <= RAM + 0x10000,
                    f"Load segment outside internal flash/DTCM: {address:#x}"
                )

    def test_512_switches_and_live_registers(self):
        machine = Machine(self.elf)
        self.assertEqual(machine.run(), 0)
        self.assertEqual(machine.saved_count, 512)
        self.assertGreaterEqual(min(machine.checks), 255)
        self.assertEqual(machine.words(self.elf.address("os_debug") + 4)[0], 512)
        self.assertEqual(machine.words(0xE000ED08)[0], FLASH)
        self.assertEqual(machine.words(0xE000ED88)[0] & 0xF00000, 0)
        self.assertEqual(machine.words(0xE000ED14)[0] & 0x30000, 0)
        self.assertEqual(machine.words(0xE000EF34)[0] & 0xC0000000, 0)
        self.assertEqual(machine.words(0xE000E010)[0], 0)
        self.assertEqual(bytes(machine.uc.mem_read(0xE000ED1F, 1)), b"\0")
        self.assertEqual(bytes(machine.uc.mem_read(0xE000ED22, 1)), b"\xf0")
        self.assertEqual(machine.words(self.elf.address("os_fault"))[0], 0)
        for task_id in range(2):
            task = machine.task(task_id)
            self.assertEqual(task[6], 256)
            self.assertGreaterEqual(task[9], 255)
            self.assertEqual(task[10], 0)
            self.assertEqual(machine.words(task[1], 8), (0xDEADBEEF,) * 8)
        print(
            "\n512 binary switches; observed saved task-stack bytes:",
            machine.maximum_saved_bytes,
            "; maximum modeled Thread PSP bytes:",
            [RAM + (i + 1) * 1024 - sp for i, sp in enumerate(machine.minimum_task_psp)],
            "; maximum modeled handler MSP bytes:",
            machine.msp_top - machine.minimum_handler_msp,
        )

    def test_probe_detects_each_corrupted_callee_saved_register(self):
        for register in range(4, 12):
            with self.subTest(register=register):
                def corrupt(machine, phase):
                    if phase == "restore" and machine.saved_count == 2:
                        sp = machine.task(0)[0] + (register - 4) * 4
                        machine.write(sp, machine.words(sp)[0] ^ 1)
                machine = Machine(self.elf, mutate=corrupt)
                self.assertEqual(machine.run(8), 5)
                self.assertEqual(machine.task(0)[10], register)

    def test_shield_led_initialization_and_blink_boundaries(self):
        leds = ((0, 0x40022000, 1), (1, 0x40020400, 14))
        for initial_iteration, expected_writes in (
            (0x1FFE, []),
            (0x3FFE, [(0, 0x4000)]),
            (0x7FFE, [(0, 0x8000), (1, 0x8000)]),
            (0xBFFE, [(0, 0xC000)]),
        ):
            with self.subTest(initial_iteration=initial_iteration):
                machine = Machine(self.elf)
                writes = []
                seeded = False
                initial_odr = 0xA155
                initial_mode = 0xAAAAAAAA
                machine.write(0x40023830, 1 << 5)
                for _, port, pin in leds:
                    machine.write(port, initial_mode)
                    machine.write(port + 4, 0xFFFF)
                    machine.write(port + 8, initial_mode)
                    machine.write(port + 12, initial_mode)
                    machine.write(port + 20, initial_odr | (1 << pin))

                def seed_iterations(uc, address, size, user):
                    nonlocal seeded
                    if address == self.elf.address("os_svc_restore"):
                        for task_id in range(2):
                            tcb = self.elf.address("os_tasks") + task_id * 48
                            machine.write(tcb + 32, initial_iteration)
                        seeded = True

                def observe_gpio(uc, access, address, size, value, user):
                    for task_id, port, pin in leds:
                        if address == port + 24:
                            # GPIO BSRR side effects are not supplied by Unicorn.
                            old = machine.words(port + 20)[0]
                            machine.write(
                                port + 20,
                                (old | (value & 0xFFFF)) & ~(value >> 16),
                            )
                        elif address == port + 20:
                            self.assertEqual(machine.current_id(), task_id)
                            self.assertEqual(
                                value & ~(1 << pin), initial_odr & ~(1 << pin)
                            )
                            writes.append((task_id, machine.task(task_id)[8]))

                machine.uc.hook_add(UC_HOOK_CODE, seed_iterations)
                machine.uc.hook_add(UC_HOOK_MEM_WRITE, observe_gpio)
                self.assertEqual(machine.run(6), 0)
                self.assertTrue(seeded)
                self.assertEqual(writes, expected_writes)
                self.assertEqual(machine.words(0x40023830)[0], (1 << 5) | (1 << 8) | (1 << 1))
                for task_id, port, pin in leds:
                    field = 3 << (pin * 2)
                    self.assertEqual(
                        machine.words(port)[0],
                        (initial_mode & ~field) | (1 << (pin * 2)),
                    )
                    self.assertEqual(machine.words(port + 4)[0], 0xFFFF & ~(1 << pin))
                    self.assertEqual(machine.words(port + 8)[0], initial_mode & ~field)
                    self.assertEqual(machine.words(port + 12)[0], initial_mode & ~field)
                    on = any(task == task_id for task, _ in expected_writes)
                    self.assertEqual(
                        machine.words(port + 20)[0],
                        (initial_odr & ~(1 << pin)) | ((1 << pin) if on else 0),
                    )

    def test_guard_and_bad_thumb_frame_are_reported(self):
        for kind, expected in (("guard", 2), ("thumb", 3)):
            with self.subTest(kind=kind):
                def corrupt(machine, phase):
                    if phase == "enter" and machine.exception == 14 and not machine.saved_count:
                        task = machine.task(0 if kind == "guard" else 1)
                        if kind == "guard":
                            machine.write(task[1], 0)
                        else:
                            machine.write(task[0] + 60, 0)
                machine = Machine(self.elf, mutate=corrupt)
                self.assertEqual(machine.run(8), expected)

    def test_extended_exception_return_is_rejected_before_save(self):
        def corrupt(machine, phase):
            if phase == "enter" and machine.exception == 14:
                machine.uc.reg_write(UC_ARM_REG_LR, 0xFFFFFFED)
        machine = Machine(self.elf, mutate=corrupt)
        self.assertEqual(machine.run(8), 1)
        self.assertEqual(machine.saved_count, 0)

    def test_returning_task_enters_the_fault_trap(self):
        def return_task(machine, phase):
            if phase == "restore" and machine.saved_count == 1:
                # This existing leaf function returns through the synthetic LR.
                machine.write(machine.task(1)[0] + 56, self.elf.address("board_shield_led3_toggle"))
        machine = Machine(self.elf, mutate=return_task)
        self.assertEqual(machine.run(8), 4)

    def test_alignment_padding_restores_exact_psp(self):
        machine = Machine(self.elf, padded=True)
        # Stop after task A's padded frame has been saved and restored once.
        self.assertEqual(machine.run(2), 0)
        self.assertTrue(machine.injected_padding)
        self.assertEqual(machine.task(0)[0] % 8, 0)
        self.assertTrue(machine.words(machine.task(0)[0] + 60)[0] & (1 << 9))
        self.assertEqual(machine.uc.reg_read(UC_ARM_REG_PSP) % 8, 4)

    def test_fpu_project_change_fails_compilation(self):
        compiler = ARGS.iar / "arm" / "bin" / "iccarm.exe"
        with tempfile.TemporaryDirectory(dir=ARGS.binary.parent) as temporary:
            command = [
                str(compiler), str(ROOT / "kernel" / "os.c"),
                "--cpu=Cortex-M7", "--fpu=VFPv5_sp", "-D", "STM32F746xx",
                "--preinclude", str(ROOT / "config" / "integer_only.h"),
                "-o", str(Path(temporary) / "forbidden.o"),
            ]
            for include in (
                ROOT / "kernel", ROOT / "vendor" / "stm32f7" / "Include",
                ROOT / "vendor" / "cmsis" / "Include",
            ):
                command += ["-I", str(include)]
            result = subprocess.run(command, capture_output=True, text=True, timeout=60)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("Milestone 1 requires FPU=None", result.stdout + result.stderr)
        project = ET.parse(ROOT / "iar" / "milestone1.ewp")
        options = {
            option.findtext("name"): option.findtext("state")
            for option in project.findall(".//configuration/settings/data/option")
        }
        self.assertEqual(options["FPU2"], "0")
        self.assertEqual(options["PreInclude"], r"$PROJ_DIR$\..\config\integer_only.h")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--binary", type=Path,
        default=ROOT / "iar" / "Debug" / "Exe" / "milestone1.out",
    )
    parser.add_argument(
        "--iar", type=Path,
        default=Path(r"C:\Program Files\IAR Systems\Embedded Workbench 9.1"),
    )
    ARGS = parser.parse_args()
    unittest.main(argv=[__file__], verbosity=2)
