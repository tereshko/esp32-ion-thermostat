"""PlatformIO post-link guard: fail the build when a project global
shares its name with a symbol the ESP32 ROM linker scripts pin to a
fixed address (e.g. `g_scan = 0x3fcef854;` in esp32s3.rom.ld).

The linker does not report such a clash: the script assignment wins,
so the project's variable silently lands on top of ROM/driver state.
That is how `ScanNet g_scan[]` corrupted the Wi-Fi driver on every
scan (2026-12-10). Only objects compiled from this project's src/
are checked; libraries are trusted to the framework's own linking.
"""
import glob
import os
import re
import subprocess

Import("env")  # noqa: F821  (provided by PlatformIO/SCons)

ASSIGN = re.compile(r"^\s*(?:PROVIDE\s*\(\s*)?([A-Za-z_]\w*)\s*=\s*0x[0-9a-fA-F]+", re.M)
DEFINED = set("BDGRSTVW")


def rom_symbols(lib_dirs):
    names = set()
    for d in lib_dirs:
        for path in glob.glob(os.path.join(d, "*.ld")):
            with open(path, encoding="utf-8", errors="replace") as f:
                names.update(ASSIGN.findall(f.read()))
    return names


def project_globals(nm, obj_dir):
    found = {}
    for obj in glob.glob(os.path.join(obj_dir, "**", "*.o"), recursive=True):
        out = subprocess.run([nm, "-g", "--defined-only", obj],
                             capture_output=True, text=True, check=True).stdout
        for line in out.splitlines():
            parts = line.split()
            if len(parts) == 3 and parts[1] in DEFINED:
                found.setdefault(parts[2], os.path.basename(obj))
    return found


def check(source, target, env):
    nm = re.sub(r"gcc$", "nm", env.subst("$CC"))
    lib_dirs = [env.subst(str(p)) for p in env.get("LIBPATH", [])]
    objs = project_globals(nm, env.subst("$BUILD_DIR/src"))
    clashes = sorted(set(objs) & rom_symbols(lib_dirs))
    if clashes:
        for name in clashes:
            print("ROM symbol clash: '%s' (defined in %s) is fixed by an ESP32 ROM "
                  "linker script; rename it or make it static." % (name, objs[name]))
        env.Exit(1)
    print("ROM symbol check: no project global collides with ROM linker symbols")


# Object-file caching must not bypass the post-link guard on a warm build.
# Always link the ELF in a fresh build directory and run this check.
env.NoCache("$BUILD_DIR/${PROGNAME}.elf")  # noqa: F821
env.AddPostAction("$BUILD_DIR/${PROGNAME}.elf", check)  # noqa: F821
