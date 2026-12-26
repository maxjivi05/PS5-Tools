#!/usr/bin/env python3
import re
import sys

ENDING = re.compile(r'^( *)"  syscall\\n"\n *"  ret\\n"\n', re.M)
HANDLER = '''
__attribute__((naked, visibility("hidden"))) void
ps5t_syscall_error(void) {
  asm(".intel_syntax noprefix\\n"
    "  push rax\\n"
    "  call __error@PLT\\n"
    "  pop rcx\\n"
    "  mov dword ptr [rax], ecx\\n"
    "  mov rax, -1\\n"
    "  mov rdx, -1\\n"
    "  ret\\n"
    );
}
'''


def convert(text, name="syscalls.c"):
    if "jb ps5t_syscall_error" in text or "__error" in text:
        raise SystemExit("gen_libc_syscalls: %s already handles errors, drop this step" % name)
    total = text.count('"  syscall\\n"')
    out, done = ENDING.subn(lambda m: '%s"  syscall\\n"\n%s"  jb ps5t_syscall_error\\n"\n%s"  ret\\n"\n' % ((m[1],) * 3), text)
    if not total or done != total:
        raise SystemExit("gen_libc_syscalls: %s has %d system calls, %d understood" % (name, total, done))
    return out + HANDLER


def main():
    if len(sys.argv) != 3:
        sys.stderr.write("usage: gen_libc_syscalls.py <sdk syscalls.c> <out.c>\n")
        return 2
    with open(sys.argv[1], encoding="utf-8") as f:
        text = convert(f.read(), sys.argv[1])
    with open(sys.argv[2], "w", encoding="utf-8") as f:
        f.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
