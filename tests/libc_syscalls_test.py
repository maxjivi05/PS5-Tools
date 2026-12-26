#!/usr/bin/env python3
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import gen_libc_syscalls as gen

SDK = os.path.join(ROOT, "upstream", "ps5-payload-sdk", "libc", "syscalls.c")
RUNNER = """
#include <stdio.h>
static int seen;
int *__error(void) { return &seen; }
long bad_call(void);
long good_call(void);
int main(void)
{
    long a = bad_call();
    int code = seen;
    seen = 7;
    long b = good_call();
    printf("%ld %d %ld %d", a, code, b, seen);
    return 0;
}
"""
checks = 0


def check(ok, what):
    global checks
    checks += 1
    if not ok:
        raise SystemExit("FAIL %s" % what)


def refused(text):
    try:
        gen.convert(text)
    except SystemExit as e:
        return "gen_libc_syscalls" in str(e)
    return False


def names(text):
    return re.findall(r"^(\w+)\((?:void)?\) \{$", text, re.M)


def stub(name, result, carry):
    return ('void\n%s() {\n  asm(".intel_syntax noprefix\\n"\n    "  mov rax, %d\\n"\n    "  %s\\n"\n    "  syscall\\n"\n    "  ret\\n"\n    );\n}\n'
            % (name, result, carry))


def run_calls():
    text = gen.convert(stub("bad_call", 22, "stc") + stub("good_call", 5, "clc")).replace('    "  syscall\\n"\n', "")
    with tempfile.TemporaryDirectory() as tmp:
        calls, runner, out = (os.path.join(tmp, n) for n in ("calls.c", "runner.c", "calls"))
        with open(calls, "w") as f:
            f.write(text)
        with open(runner, "w") as f:
            f.write(RUNNER)
        cc = os.environ.get("CC", "cc")
        subprocess.run([cc, "-w", "-O1", "-masm=intel", "-fPIC", "-fcf-protection=none", "-fomit-frame-pointer", "-c", "-o", calls + ".o", calls], check=True)
        subprocess.run([cc, "-o", out, runner, calls + ".o"], check=True)
        return subprocess.run([out], check=True, capture_output=True, text=True).stdout


def main():
    with open(SDK, encoding="utf-8") as f:
        sdk = f.read()
    fixed = gen.convert(sdk)
    check(names(fixed) == names(sdk) + ["ps5t_syscall_error"], "every function of the SDK is kept")
    check(fixed.count("jb ps5t_syscall_error") == fixed.count('"  syscall\\n"') == sdk.count('"  syscall\\n"'), "every call checks for an error")
    check(fixed.replace('    "  jb ps5t_syscall_error\\n"\n', "").replace(gen.HANDLER, "") == sdk, "nothing else changes")
    for name in ("readlink", "dup", "statfs", "fchown", "lchown"):
        check(name in names(sdk), "%s is covered" % name)
    check(refused(fixed), "an SDK that already does this is refused")
    check(refused(sdk.replace('"  syscall\\n"\n    "  ret\\n"', '"  syscall\\n"\n    "  jmp rcx\\n"', 1)), "a call it does not understand is refused")
    check(refused(""), "an empty file is refused")
    check(run_calls() == "-1 22 5 7", "a failed call returns -1 and sets errno, a good one keeps both")
    print("libc syscalls test: %d checks passed" % checks)


main()
