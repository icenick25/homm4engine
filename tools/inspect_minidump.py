#!/usr/bin/env python3
import struct
import sys

from minidump.minidumpfile import MinidumpFile


def main() -> int:
    dump = MinidumpFile.parse(sys.argv[1])
    record = dump.exception.exception_records[0]
    thread = next(item for item in dump.threads.threads if item.ThreadId == record.ThreadId)
    context = thread.ContextObject
    print(f"thread=0x{record.ThreadId:x} rip=0x{context.Rip:x} rsp=0x{context.Rsp:x}")
    print("registers:")
    for name in ("Rax", "Rbx", "Rcx", "Rdx", "Rsi", "Rdi", "R8", "R9", "R10", "R11", "R12", "R13", "R14", "R15"):
        print(f"  {name.lower()}=0x{getattr(context, name):x}")

    reader = dump.get_reader()
    stack = reader.read(context.Rsp, 0x1000)
    print("module-looking stack values:")
    found = set()
    for offset in range(0, len(stack) - 7, 8):
        value = struct.unpack_from("<Q", stack, offset)[0]
        for module in dump.modules.modules:
            if module.baseaddress <= value < module.endaddress:
                key = (module.name, value - module.baseaddress)
                if key not in found:
                    found.add(key)
                    print(f"  rsp+0x{offset:04x} {module.name}+0x{key[1]:x} absolute=0x{value:x}")
                break
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
