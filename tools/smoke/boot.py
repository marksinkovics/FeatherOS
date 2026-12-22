import re

READY_MESSAGE = "KERN/I: Kernel initialization complete"
TIMER_STARTED_MESSAGE = "KERN/I: Timer started at 100 Hz"
SHELL_BANNER = "FeatherOS shell. Type 'help' for commands."
VFS_MESSAGE = "KERN/I: VFS: hello.txt read passed"
ROOT_MESSAGE = "KERN/I: VFS: / is vda1 ext4, read-write"
INIT_MESSAGE = "KERN/I: Init: starting /sbin/init from the root"
RESCUE_INIT_MESSAGE = "KERN/I: Init: starting /system/init from the initramfs"
ETC_MESSAGE = "KERN/I: VFS: /etc is the root's own directory"
ELF_LOAD_MESSAGE = "KERN/I: ELF64: test image loaded into user address space"
USER_MODE_MESSAGES = {
    "x86_64": "KERN/I: ELF64: ring 3 console and exit syscalls passed",
    "aarch64": "KERN/I: ELF64: EL0 console and exit syscalls passed",
}
USER_MODE_TAIL = (
    rb"(?:KERN/USERFAULT[^\n]*\n)?"
    rb"KERN/I: ELF64: two isolated user programs exited and were reaped"
)
# The console program's character comes first; a user-fault line may follow it.
USER_MODE_OUTPUTS = {
    "x86_64": re.compile(rb"U" + USER_MODE_TAIL),
    "aarch64": re.compile(rb"A" + USER_MODE_TAIL),
}
PCI_LINE_PATTERN = (
    r"KERN/I: PCI: [0-9a-f]{2}:[0-9a-f]{2}\.[0-7] "
    r"[0-9a-f]{4}:[0-9a-f]{4} class [0-9a-f]{6}"
)
# x86-64 lists the legacy virtio-blk device, AArch64 virt's PCIe host bridge.
PCI_EXPECTED_DEVICES = {
    "x86_64": "1af4:1001 class 010000",
    "aarch64": "1b36:0008 class 060000",
}
PANIC_MARKER = "KERN/PANIC:"
MAX_CPU_PROTECTIONS = {
    "x86_64": "KERN/I: CPU protections: SMEP SMAP RDRAND",
    "aarch64": "KERN/I: CPU protections: PAN RNDR",
}
APIC_MESSAGES = {
    "x2apic": "KERN/I: Local APIC: x2APIC mode (apic=x2apic)",
    "ignored": (
        "KERN/I: Local APIC: apic=x2apic ignored, the CPU has no x2APIC"
    ),
}
TIMER_RUN_MESSAGE = "KERN/TIMER: periodic ticks passed"
APIC_TICK_MESSAGE = (
    "KERN/I: Timer: tick from the local APIC timer, the PIT is not "
    "programmed, IRQ0 masked"
)
# Lines a run must show; during a TIMER run they must come before its end.
CALIBRATE_MESSAGES = {
    "hpet": [
        "KERN/I: Timer calibration: LAPIC timer from HPET "
        "(calibrate= forced it)",
        APIC_TICK_MESSAGE,
    ],
    "pmtimer": [
        "KERN/I: Timer calibration: LAPIC timer from ACPI PM timer "
        "(calibrate= forced it)",
        APIC_TICK_MESSAGE,
    ],
    "pit": [
        "KERN/I: Timer calibration: LAPIC timer from PIT "
        "(calibrate= forced it)"
    ],
    "unavailable": [
        "KERN/I: Timer calibration: calibrate=cpuid is not available for "
        "the LAPIC timer"
    ],
    "agree": [
        "KERN/I: Timer calibration: LAPIC timer from HPET "
        "(agrees with ACPI PM timer)",
        APIC_TICK_MESSAGE,
    ],
    "noarat": [
        "KERN/I: Timer: the local APIC timer is not the tick (no ARAT), "
        "using the PIT"
    ],
}
EXPECTED_ARCHITECTURE = {
    "x86_64": "KERN/I: Architecture: x86_64",
    "aarch64": "KERN/I: Architecture: aarch64",
}
QEMU_CPU_COUNT = 4
SMP_MESSAGE = f"KERN/I: SMP: {QEMU_CPU_COUNT} CPUs online with IPIs and timers"
# QEMU gives the first NIC 52:54:00:12:34:56, and slirp answers ARP for
# 10.0.2.2 as 52:55:0a:00:02:02. Its router fe80::2 advertises fec0::/64, and
# it answers neighbor solicitations for fec0::2 as 52:56 and the address's
# last 32 bits.
NETWORK_MESSAGE = "KERN/I: Network: virtio-net 52:54:00:12:34:56"
NETWORK_E1000E_MESSAGE = "KERN/I: Network: e1000e 52:54:00:12:34:56"
# init's DHCP client leases slirp's only address.
NETWORK_DHCP_MESSAGE = "KERN/I: Network: IPv4 10.0.2.15/24 via 10.0.2.2"
DHCP_LEASED_MESSAGE = b"dhcp: leased "
NETWORK_IPV6_MESSAGE = (
    "KERN/I: Network: IPv6 fe80::5054:ff:fe12:3456 and "
    "fec0::5054:ff:fe12:3456/64 via fe80::2"
)
