#!/usr/bin/env python3
"""Builds the game module on the device from the player's own program file.

    libpyexec.so -u <kit>/build/title_build.py --kit <kit> --libdir <libdir> --code <code.bin>
        --exheader <exheader.bin> --work <workdir> --out <file.so> --jobs 6

The translator turns the ARM program into C++, the bundled compiler builds it and the linker joins the
objects into one shared library. Progress goes to standard output as one JSON object per line; other lines
are log text. The last line is {"result":"ok"} or {"result":"failed","message":"..."}.

An interrupted build resumes: the translation is kept under a key of its inputs and every finished object
under a digest of its source, flags, headers and compiler. On a desktop, --zig and --python name the
compiler and the interpreter for the translator.
"""
import argparse
import hashlib
import json
import os
import shutil
import signal
import subprocess
import sys
import threading
import time

SCRIPT = "title_build.py"
EXPORTS = ("triaevum_title_whole_aot_query", "triaevum_title_aot_query")
ON_ANDROID = hasattr(sys, "getandroidapilevel")
KEEP_FREE_MB = 500
TRANSLATE_FREE_MB = 1700
STAGE_SECONDS = (300.0, 240.0)
STAGE_RANGE = ((0, 55), (55, 100))

PRINT_LOCK = threading.Lock()
CHILDREN_LOCK = threading.Lock()
CHILDREN = {}
STOPPING = False


class Failure(Exception):
    pass


def say(text):
    with PRINT_LOCK:
        print(text, flush=True)


def report(**fields):
    say(json.dumps(fields, separators=(",", ":")))


# ---- child processes ------------------------------------------------------------------------------

def spawn(cmd, env, log_path, cwd=None):
    """Starts a child in its own process group, so that its helpers end with it."""
    with open(log_path, "wb") as log, CHILDREN_LOCK:
        if STOPPING:
            raise Failure("The build was stopped.")
        child = subprocess.Popen([str(c) for c in cmd], env=env, cwd=cwd, stdin=subprocess.DEVNULL,
                                 stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
        CHILDREN[child.pid] = child
    return child


def forget(child):
    with CHILDREN_LOCK:
        CHILDREN.pop(child.pid, None)


def end_children():
    for pid in list(CHILDREN):
        for kill in (os.killpg, os.kill):
            try:
                kill(pid, signal.SIGKILL)
            except OSError:
                pass


def on_term(signum, frame):
    global STOPPING
    STOPPING = True
    end_children()
    os.write(1, b'\n{"result":"failed","message":"The build was stopped."}\n')
    os._exit(143)


def tail(path, lines=25):
    try:
        with open(path, "rb") as f:
            return "\n".join(f.read().decode("utf-8", "replace").strip().splitlines()[-lines:])
    except OSError:
        return ""


# ---- system numbers -------------------------------------------------------------------------------

def mem_available_mb():
    try:
        with open("/proc/meminfo") as f:
            for line in f:
                if line.startswith("MemAvailable:"):
                    return int(line.split()[1]) // 1024
    except OSError:
        pass
    return None


def resident_mb(pid):
    """Resident memory of a child and its direct helpers (the compiler driver starts one)."""
    total = 0
    pids = [pid]
    try:
        with open(f"/proc/{pid}/task/{pid}/children") as f:
            pids += [int(p) for p in f.read().split()]
    except (OSError, ValueError):
        pass
    for p in pids:
        try:
            with open(f"/proc/{p}/status") as f:
                for line in f:
                    if line.startswith("VmRSS:"):
                        total += int(line.split()[1]) // 1024
        except OSError:
            pass
    return total


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


# ---- the compiler ---------------------------------------------------------------------------------

class Toolchain:
    def __init__(self, a, tmp):
        self.kit, self.libdir = a.kit, a.libdir
        self.zig = a.zig or os.path.join(a.libdir, "libzig.so")
        with open(os.path.join(a.kit, "build", "flags.json")) as f:
            self.spec = json.load(f)
        sysroot = os.path.join(a.kit, "sysroot")
        self.crt = os.path.join(sysroot, "usr", "lib", "aarch64-linux-android", str(self.spec["api"]))
        libc = os.path.join(a.work, "libc.txt")
        with open(libc, "w") as f:
            f.write(f"include_dir={sysroot}/usr/include\n"
                    f"sys_include_dir={sysroot}/usr/include/aarch64-linux-android\n"
                    f"crt_dir={self.crt}\ncc_dir={self.crt}\n"
                    "msvc_lib_dir=\nkernel32_lib_dir=\ndarwin_sdk_dir=\n")
        self.cache = os.path.join(a.work, "zig-local")
        self.env = dict(os.environ, ZIG_LIBC=libc, ZIG_LIB_DIR=os.path.join(a.kit, "zig", "lib"),
                        ZIG_GLOBAL_CACHE_DIR=os.path.join(a.work, "zig-global"),
                        ZIG_LOCAL_CACHE_DIR=self.cache, TMPDIR=tmp, HOME=a.work)

    def expand(self, args, gen=""):
        return [x.replace("{kit}", self.kit).replace("{gen}", gen).replace("{libdir}", self.libdir) for x in args]

    def profiled(self, src):
        """Whether a source is compiled with the profile. The profile costs compile time, so only the busiest are."""
        only = self.spec.get("profile_sources")
        return "profile_flags" in self.spec and (only is None or os.path.basename(src)[:-4] in only)

    def compile_cmd(self, src, obj, gen, flags_key):
        s = self.spec
        profile = s["profile_flags"] if self.profiled(src) else []
        return [self.zig, "cc", "-target", s["target"], *self.expand(s["common_flags"], gen),
                *self.expand(profile, gen), *self.expand(s[flags_key], gen), *self.expand(s["include_flags"], gen),
                "-c", src, "-o", obj]

    def link_cmd(self, objects, out, response):
        s = self.spec
        with open(response, "w") as f:
            f.write("\n".join(objects) + "\n")
        return [self.zig, "cc", "-target", s["target"], *self.expand(s["common_link_flags"]), "-shared",
                "-o", out, "@" + response, "-L" + self.libdir, "-L" + self.crt,
                f"-Wl,-soname,{s['module_name']}", *self.expand(s["link_flags"])]

    def key(self, gen):
        """What every object depends on besides its own source: flags, headers, profile and compiler."""
        h = hashlib.sha256(json.dumps(self.spec, sort_keys=True).encode())
        for root in ("project", "sysroot", os.path.join("zig", "lib", "include")):
            for d, dirs, files in os.walk(os.path.join(self.kit, root)):
                dirs.sort()
                for name in sorted(files):
                    full = os.path.join(d, name)
                    h.update(f"{os.path.relpath(full, self.kit)}\0{sha256_file(full)}\0".encode())
        for name in sorted(os.listdir(gen)):
            if name.endswith(".h"):
                h.update(f"{name}\0{sha256_file(os.path.join(gen, name))}\0".encode())
        profile = os.path.join(self.kit, "build", "title.profdata")
        if os.path.isfile(profile):
            h.update(sha256_file(profile).encode())
        h.update(str(os.path.getsize(self.zig)).encode())
        return h.hexdigest()


# ---- translation ----------------------------------------------------------------------------------

def translate_key(a):
    h = hashlib.sha256()
    for path in (a.code, a.exheader):
        h.update(sha256_file(path).encode())
    base = os.path.join(a.kit, "translator")
    for d, dirs, files in os.walk(base):
        dirs[:] = sorted(x for x in dirs if x != "__pycache__")
        for name in sorted(files):
            full = os.path.join(d, name)
            h.update(f"{os.path.relpath(full, base)}\0{sha256_file(full)}\0".encode())
    return h.hexdigest()


def run_stage(index, cmd, env, cwd, log):
    """Runs one translator stage; the percentage follows elapsed time and slows near the stage's end."""
    low, high = STAGE_RANGE[index]
    expected = STAGE_SECONDS[index]
    start = time.monotonic()
    child = spawn(cmd, env, log, cwd)
    next_line = 0.0
    try:
        while child.poll() is None:
            elapsed = time.monotonic() - start
            if elapsed >= next_line:
                part = elapsed / expected
                part = part * 0.9 if part < 1 else 1 - 0.1 / part
                report(step="translate", percent=int(low + (high - low) * part))
                next_line = elapsed + 3.0
            time.sleep(0.25)
    finally:
        forget(child)
    say(f"translator stage {'AB'[index]}: exit {child.returncode}, {time.monotonic() - start:.0f} s")
    if child.returncode != 0:
        say(tail(log))
        if child.returncode == -signal.SIGKILL:
            raise Failure("The headset ran out of memory while translating the game. Close other apps and try again.")
        raise Failure("The game program could not be translated.")


def translate(a, tmp):
    root = os.path.join(a.work, "translated")
    gen = os.path.join(root, "cpp")
    key_file = os.path.join(root, "key.txt")
    key = translate_key(a)
    try:
        with open(key_file) as f:
            if f.read().strip() == key:
                say("translation kept from the previous run")
                report(step="translate", percent=100)
                return gen
    except OSError:
        pass
    report(step="translate", percent=0)
    shutil.rmtree(root, ignore_errors=True)
    os.makedirs(gen)
    # A writable copy: the translator resolves its tables relative to its own repository paths.
    tree = os.path.join(a.work, "tree")
    shutil.rmtree(tree, ignore_errors=True)
    shutil.copytree(os.path.join(a.kit, "translator"), tree)
    runtime = os.path.join(tree, "tools", "oot3d", "native_a32_runtime")
    python = a.python or sys.executable
    if ON_ANDROID and not a.python:
        python = os.path.join(a.libdir, "libpyexec.so")
    env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1", PYTHONUNBUFFERED="1", TMPDIR=tmp)
    program = os.path.join(root, "aot_program.json")
    available = mem_available_mb()
    if available is not None and available < TRANSLATE_FREE_MB:
        say(f"low memory before translating: {available} MB available")
    run_stage(0, [python, os.path.join(runtime, "generate_whole_aot.py"), "--code", a.code,
                  "--exheader", a.exheader, "--output", program,
                  "--inventory-output", os.path.join(root, "inventory.csv"), "--include-instructions"],
              env, runtime, os.path.join(tmp, "stage-a.log"))
    run_stage(1, [python, os.path.join(runtime, "generate_whole_aot_cpp.py"), "--program", program,
                  "--code", a.code, "--output", gen, "--shards", "256", "--shard-strategy", "affinity"],
              env, runtime, os.path.join(tmp, "stage-b.log"))
    os.remove(program)
    shutil.rmtree(tree, ignore_errors=True)
    # The key goes last: an interrupted translation has none and starts again.
    with open(key_file + ".partial", "w") as f:
        f.write(key)
    os.replace(key_file + ".partial", key_file)
    report(step="translate", percent=100)
    return gen


# ---- compilation ----------------------------------------------------------------------------------

class Unit:
    def __init__(self, src, name, flags_key, scale, profiled):
        self.src, self.name, self.flags_key, self.profiled = src, name, flags_key, profiled
        self.size = os.path.getsize(src)
        # Compiler memory in MB, fitted to measured peaks; the table file is large but cheap per byte.
        kb = self.size / 1024.0
        table = kb > 6000
        self.estimate = (150 + kb * 0.052) if table else (90 + kb * 0.27) * scale
        self.child = self.obj = self.kept = self.log = None
        self.retried = False


def compile_all(tc, a, gen, tmp):
    names = sorted(f for f in os.listdir(gen) if f.endswith(".cpp"))
    if not names:
        raise Failure("The translated game program is empty.")
    scale = float(tc.spec.get("memory_scale", 1.0))
    units = []
    for n in names:
        src = os.path.join(gen, n)
        profiled = tc.profiled(src)
        units.append(Unit(src, n[:-4], "shard_flags", scale if profiled else 1.0, profiled))
    for item in tc.spec["support_sources"]:
        base = os.path.basename(item["src"])[:-4]
        src = os.path.join(tc.kit, "project", item["src"])
        units.append(Unit(src, "support-" + base, item["flags"], 1.0, tc.profiled(src)))
    cache = os.path.join(a.work, "objects")
    os.makedirs(cache, exist_ok=True)
    key = tc.key(gen)
    total, done = len(units), 0
    waiting = []
    for u in units:
        u.kept = os.path.join(cache, hashlib.sha256(
            f"{key}\0{u.flags_key}\0{u.name}\0{sha256_file(u.src)}".encode()).hexdigest() + ".o")
        if os.path.isfile(u.kept):
            done += 1
        else:
            waiting.append(u)
    say(f"{done} of {total} objects kept from earlier runs, {mem_available_mb()} MB of memory available")
    report(step="compile", done=done, total=total)
    waiting.sort(key=lambda u: -u.estimate)
    alone, running = [], []

    def start(u):
        u.obj = u.kept + ".partial"
        u.log = os.path.join(tmp, u.name + ".log")
        u.started = time.monotonic()
        u.child = spawn(tc.compile_cmd(u.src, u.obj, gen, u.flags_key), tc.env, u.log)
        running.append(u)

    def room_for(u):
        available = mem_available_mb()
        if available is None:
            return True
        growing = sum(max(0, r.estimate - resident_mb(r.child.pid)) for r in running)
        return available - growing - u.estimate >= KEEP_FREE_MB

    try:
        while waiting or alone or running:
            for u in list(running):
                code = u.child.poll()
                if code is None:
                    continue
                running.remove(u)
                forget(u.child)
                if code == 0 and os.path.isfile(u.obj):
                    os.replace(u.obj, u.kept)
                    done += 1
                    say(f"compiled {u.name} in {time.monotonic() - u.started:.0f} s")
                    report(step="compile", done=done, total=total)
                    continue
                text = tail(u.log)
                say(f"{u.name} failed with exit {code}\n{text}")
                # The driver reports a helper that was killed as an ordinary failure with this text.
                killed = code < 0 or code >= 128 or any(
                    w in text.lower() for w in ("signal", "out of memory", "outofmemory", "terminated unexpectedly",
                                                "crashed"))
                if killed and not u.retried:
                    u.retried = True
                    alone.append(u)
                elif killed:
                    raise Failure("The headset ran out of memory while building the game. Close other apps and try again.")
                else:
                    raise Failure(f"A part of the game program could not be compiled ({u.name}).")
            if waiting and not alone and len(running) < a.jobs:
                # The largest file that fits now, or the largest one when nothing is running.
                pick = next((u for u in waiting if room_for(u)), None) if running else waiting[0]
                if pick:
                    waiting.remove(pick)
                    start(pick)
                    continue
            elif alone and not running:
                start(alone.pop(0))
                while running[0].child.poll() is None:
                    time.sleep(0.2)
                continue
            time.sleep(0.2)
    except BaseException:
        end_children()
        raise
    # The linker keeps the first copy of a shared inline function, so the profiled objects come first.
    return [u.kept for u in sorted(units, key=lambda u: not u.profiled)]


# ---- link -----------------------------------------------------------------------------------------

def link(tc, a, objects, tmp):
    report(step="link", percent=0)
    partial = os.path.join(os.path.dirname(a.out), f".{os.path.basename(a.out)}.partial")
    log = os.path.join(tmp, "link.log")
    start = time.monotonic()
    child = spawn(tc.link_cmd(objects, partial, os.path.join(tmp, "link.rsp")), tc.env, log)
    code = child.wait()
    forget(child)
    say(f"link: exit {code}, {time.monotonic() - start:.0f} s")
    if code != 0 or not os.path.isfile(partial):
        say(tail(log, 40))
        raise Failure("The game module could not be linked.")
    os.chmod(partial, 0o500)
    if ON_ANDROID:
        import ctypes
        try:
            module = ctypes.CDLL(partial)
            for name in EXPORTS:
                getattr(module, name)
        except (OSError, AttributeError) as e:
            say(str(e))
            os.remove(partial)
            raise Failure("The finished game module could not be loaded.") from None
    os.replace(partial, a.out)
    say(f"module: {os.path.getsize(a.out)} bytes")
    report(step="link", percent=100)


# ---- one build at a time --------------------------------------------------------------------------

def is_build(pid):
    if pid <= 1 or pid == os.getpid():
        return False
    try:
        with open(f"/proc/{pid}/cmdline", "rb") as f:
            return SCRIPT.encode() in f.read()
    except OSError:
        return False


def take_over(work):
    """Ends a live earlier build of this work folder, then holds the folder's lock until exit."""
    import fcntl
    pid_file = os.path.join(work, "build.pid")
    lock = os.open(os.path.join(work, "build.lock"), os.O_RDWR | os.O_CREAT, 0o600)
    deadline = time.monotonic() + 20
    asked = False
    while True:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            break
        except OSError:
            pass
        try:
            with open(pid_file) as f:
                pid = int(f.read().strip())
        except (OSError, ValueError):
            pid = 0
        if is_build(pid):
            late = time.monotonic() > deadline - 10
            if not asked or late:
                say("ending an earlier build of the same folder")
                asked = True
                try:
                    os.kill(pid, signal.SIGKILL if late else signal.SIGTERM)
                except OSError:
                    pass
        if time.monotonic() > deadline:
            raise Failure("Another build is still running.")
        time.sleep(0.5)
    # Compilers left behind by a build that was killed outright.
    marker = os.path.join(work, "").encode()
    for name in os.listdir("/proc"):
        if not name.isdigit() or int(name) == os.getpid():
            continue
        try:
            if os.stat(f"/proc/{name}").st_uid != os.getuid():
                continue
            with open(f"/proc/{name}/cmdline", "rb") as f:
                line = f.read()
            with open(f"/proc/{name}/stat") as f:
                parent = int(f.read().rsplit(")", 1)[1].split()[1])
            if parent == 1 and marker in line and SCRIPT.encode() not in line:
                os.kill(int(name), signal.SIGKILL)
        except (OSError, ValueError, IndexError):
            pass
    with open(pid_file, "w") as f:
        f.write(str(os.getpid()))
    return lock


def clear(folder):
    for name in os.listdir(folder):
        full = os.path.join(folder, name)
        if os.path.isdir(full) and not os.path.islink(full):
            shutil.rmtree(full, ignore_errors=True)
        else:
            try:
                os.remove(full)
            except OSError:
                pass


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    for name in ("kit", "libdir", "code", "exheader", "work", "out"):
        ap.add_argument("--" + name, required=True)
    ap.add_argument("--jobs", type=int, default=6)
    ap.add_argument("--zig", default="")
    ap.add_argument("--python", default="")
    a = ap.parse_args()
    for name in ("kit", "libdir", "code", "exheader", "work", "out"):
        setattr(a, name, os.path.abspath(getattr(a, name)))
    a.jobs = max(1, a.jobs)
    signal.signal(signal.SIGTERM, on_term)
    message = None
    try:
        for path in (a.code, a.exheader):
            if not os.path.isfile(path):
                raise Failure("The game program file is missing.")
        os.makedirs(a.work, exist_ok=True)
        os.makedirs(os.path.dirname(a.out), exist_ok=True)
        lock = take_over(a.work)
        tmp = os.path.join(a.work, "tmp")
        shutil.rmtree(tmp, ignore_errors=True)
        os.makedirs(tmp)
        tc = Toolchain(a, tmp)
        shutil.rmtree(tc.cache, ignore_errors=True)
        gen = translate(a, tmp)
        objects = compile_all(tc, a, gen, tmp)
        link(tc, a, objects, tmp)
        clear(a.work)
        os.close(lock)
    except Failure as e:
        message = str(e)
    except OSError as e:
        import errno
        say(f"{type(e).__name__}: {e}")
        message = ("There is not enough free storage to build the game." if e.errno == errno.ENOSPC
                   else "A file could not be read or written while building the game.")
    except Exception as e:
        import traceback
        say(traceback.format_exc())
        message = f"The build stopped unexpectedly ({type(e).__name__})."
    if message:
        end_children()
        report(result="failed", message=message)
        return 1
    report(result="ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
