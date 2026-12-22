#!/usr/bin/env python3
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GUARDED = re.compile(r"\b(kernel_\w+|mdbg_\w+|dlopen|dlsym|dlclose)\s*\(")
FUNCTION = re.compile(r"^(?:static )?[\w\s\*]+?\b(\w+)\([^;]*\)\n\{\n(.*?)^\}", re.M | re.S)
WAITS = re.compile(r"\b(usleep|sleep_ms|waitpid|nanosleep|sleep|pthread_join)\s*\(")
UNCHECKED = re.compile(r"\b(kernel_get_proc\w*|kernel_getlong|kernel_getint|kernel_dynlib_obj|kernel_get_vmem_\w+|kernel_set_vmem_\w+|kernel_mprotect|kernel_proc_\w+)\s*\(")
STEP = re.compile(r"plat_kernel_(un)?lock\(\);|\breturn\b|\b\w+\s*\(")


def problems(text):
    bodies = FUNCTION.findall(text)
    names = {name for name, _ in bodies}
    takers = {name for name, body in bodies if "plat_kernel_lock();" in body}
    grown = True
    while grown:
        more = {name for name, body in bodies if name not in takers and any(re.search(r"\b%s\s*\(" % t, body) for t in takers)}
        takers |= more
        grown = bool(more)
    found, calls = [], 0
    for name, body in bodies:
        if name in ("plat_kernel_lock", "plat_kernel_unlock"):
            continue
        held = False
        for m in STEP.finditer(body):
            word = m.group(0)
            if word == "plat_kernel_lock();":
                if held:
                    found.append("%s takes the lock twice" % name)
                held = True
            elif word == "plat_kernel_unlock();":
                held = False
            elif word == "return":
                if held:
                    found.append("%s returns with the lock" % name)
            elif GUARDED.match(word) and GUARDED.match(word).group(1) not in names:
                calls += 1
                if not held:
                    found.append("%s calls %s without the lock" % (name, word))
            elif held and (WAITS.match(word) or re.match(r"\w+", word).group(0) in takers):
                found.append("%s calls %s with the lock" % (name, word))
        if held:
            found.append("%s keeps the lock" % name)
    return found, calls


def main():
    good = "static int f(void)\n{\n    plat_kernel_lock();\n    kernel_getint(1);\n    plat_kernel_unlock();\n    return 0;\n}\n"
    checks = 0
    for text, want in ((good, 0), (good.replace("    plat_kernel_unlock();\n", ""), 2), (good.replace("    plat_kernel_lock();\n", ""), 1),
                       (good.replace("kernel_getint(1)", "usleep(1)"), 1),
                       (good + "\n" + good.replace(" f(", " g(").replace("kernel_getint(1)", "f()"), 1)):
        found, _ = problems(text)
        if len(found) != want:
            sys.exit("kernel_lock_test: expected %d problems, got %s" % (want, found))
        checks += 1
    calls = 0
    for path in sorted(glob.glob(os.path.join(ROOT, "src", "**", "*.c"), recursive=True)):
        with open(path) as f:
            found, n = problems(f.read())
        if found:
            sys.exit("%s: %s" % (os.path.relpath(path, ROOT), "; ".join(found)))
        calls += n
    with open(os.path.join(ROOT, "src", "platform", "ingame_ps5.c")) as f:
        found = UNCHECKED.findall(f.read())
    if found or not UNCHECKED.search("kernel_getlong(at)"):
        sys.exit("ingame_ps5.c follows kernel pointers without a check: %s" % ", ".join(found))
    checks += 1
    if calls < 20:
        sys.exit("kernel_lock_test: only %d calls found" % calls)
    print("kernel_lock_test: %d checks passed" % (checks + calls))


if __name__ == "__main__":
    main()
