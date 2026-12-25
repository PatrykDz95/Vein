#!/usr/bin/env python3
"""Where a WebAssembly program's bytes go, by function.

    VEIN_KEEP_NAMES=1 tools/build-mcu.sh mcublink.vein_main /tmp/blink.wasm
    tools/wasm-size.py /tmp/blink.wasm [--top N] [--grep TEXT] [--why NAME]

Lists the biggest function bodies with their names (from the name section), totals by name
prefix (std.*, vein.*, ...), and how much is reachable from the exports (calls, plus every
function an indirect call could reach through the table). --why NAME prints one chain of calls
from an export to the first function whose name contains NAME, to find what pulls it in.

On a microcontroller wasm3 compiles every function a program calls, so these bytes show up
several times over in RAM. Without VEIN_KEEP_NAMES the names are gone and functions show as fN.
"""
import signal
import sys
from collections import defaultdict, deque

signal.signal(signal.SIGPIPE, signal.SIG_DFL)  # quiet when piped into head


def uleb(b, i):
    r = s = 0
    while True:
        x = b[i]
        i += 1
        r |= (x & 0x7F) << s
        s += 7
        if x < 0x80:
            return r, i


def sleb(b, i):
    r = s = 0
    while True:
        x = b[i]
        i += 1
        r |= (x & 0x7F) << s
        s += 7
        if x < 0x80:
            if x & 0x40:
                r -= 1 << s
            return r, i


def skip_blocktype(b, i):
    if b[i] == 0x40 or b[i] in (0x7F, 0x7E, 0x7D, 0x7C, 0x7B, 0x70, 0x6F):
        return i + 1
    _, i = sleb(b, i)
    return i


def memarg(b, i):
    _, i = uleb(b, i)
    _, i = uleb(b, i)
    return i


def scan_calls(b, i, end):
    """The functions a body calls directly, and whether it calls indirectly."""
    calls = set()
    indirect = False
    refs = set()
    while i < end:
        op = b[i]
        i += 1
        if op in (0x02, 0x03, 0x04):
            i = skip_blocktype(b, i)
        elif op in (0x0C, 0x0D):
            _, i = uleb(b, i)
        elif op == 0x0E:
            n, i = uleb(b, i)
            for _ in range(n + 1):
                _, i = uleb(b, i)
        elif op == 0x10 or op == 0x12:
            f, i = uleb(b, i)
            calls.add(f)
        elif op == 0x11 or op == 0x13:
            _, i = uleb(b, i)
            _, i = uleb(b, i)
            indirect = True
        elif op == 0x1C:
            n, i = uleb(b, i)
            i += n
        elif op in (0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26):
            _, i = uleb(b, i)
        elif 0x28 <= op <= 0x3E:
            i = memarg(b, i)
        elif op in (0x3F, 0x40):
            _, i = uleb(b, i)
        elif op == 0x41:
            _, i = sleb(b, i)
        elif op == 0x42:
            _, i = sleb(b, i)
        elif op == 0x43:
            i += 4
        elif op == 0x44:
            i += 8
        elif op == 0xD0:
            i += 1
        elif op == 0xD2:
            f, i = uleb(b, i)
            refs.add(f)
        elif op == 0xFC:
            sub, i = uleb(b, i)
            if sub in (8,):
                _, i = uleb(b, i)
                i += 1
            elif sub in (9, 13, 15, 16, 17):
                _, i = uleb(b, i)
            elif sub in (10, 14):
                _, i = uleb(b, i)
                _, i = uleb(b, i)
            elif sub == 11:
                i += 1
            elif sub == 12:
                _, i = uleb(b, i)
                _, i = uleb(b, i)
        elif op == 0xFD:
            raise ValueError("SIMD in a program for wasm3")
        # everything else has no immediates
    return calls, indirect, refs


def parse(path):
    b = open(path, "rb").read()
    assert b[:4] == b"\0asm"
    i = 8
    imports = 0
    names = {}
    bodies = []
    exports = []
    table_funcs = set()
    while i < len(b):
        sid = b[i]
        size, i = uleb(b, i + 1)
        end = i + size
        if sid == 2:
            n, j = uleb(b, i)
            for _ in range(n):
                ml, j = uleb(b, j)
                j += ml
                fl, j = uleb(b, j)
                j += fl
                kind = b[j]
                j += 1
                if kind == 0:
                    _, j = uleb(b, j)
                    imports += 1
                elif kind == 1:
                    j += 1
                    flags, j = uleb(b, j)
                    _, j = uleb(b, j)
                    if flags & 1:
                        _, j = uleb(b, j)
                elif kind == 2:
                    flags, j = uleb(b, j)
                    _, j = uleb(b, j)
                    if flags & 1:
                        _, j = uleb(b, j)
                elif kind == 3:
                    j += 2
        elif sid == 7:
            n, j = uleb(b, i)
            for _ in range(n):
                nl, j = uleb(b, j)
                name = b[j:j + nl].decode()
                j += nl
                kind = b[j]
                idx, j = uleb(b, j + 1)
                if kind == 0:
                    exports.append((name, idx))
        elif sid == 9:
            n, j = uleb(b, i)
            for _ in range(n):
                flags, j = uleb(b, j)
                if flags == 0:
                    while b[j] != 0x0B:
                        j += 1
                    j += 1
                    cnt, j = uleb(b, j)
                    for _ in range(cnt):
                        f, j = uleb(b, j)
                        table_funcs.add(f)
                else:
                    raise ValueError("element segment kind %d not handled" % flags)
        elif sid == 10:
            n, j = uleb(b, i)
            for _ in range(n):
                sz, j = uleb(b, j)
                bodies.append((j, j + sz))
                j += sz
        elif sid == 0:
            nl, j = uleb(b, i)
            if b[j:j + nl] == b"name":
                j += nl
                while j < end:
                    sub = b[j]
                    ssz, j = uleb(b, j + 1)
                    send = j + ssz
                    if sub == 1:
                        cnt, k = uleb(b, j)
                        for _ in range(cnt):
                            idx, k = uleb(b, k)
                            ln, k = uleb(b, k)
                            names[idx] = b[k:k + ln].decode(errors="replace")
                            k += ln
                    j = send
        i = end
    funcs = {}
    for n, (s, e) in enumerate(bodies):
        idx = imports + n
        # skip the locals
        j = s
        cnt, j = uleb(b, j)
        for _ in range(cnt):
            _, j = uleb(b, j)
            j += 1
        calls, indirect, refs = scan_calls(b, j, e)
        funcs[idx] = dict(size=e - s, calls=calls, indirect=indirect, refs=refs,
                          name=names.get(idx, "f%d" % idx))
    return dict(size=len(b), imports=imports, names=names, funcs=funcs, exports=exports,
                table=table_funcs)


def clean(name):
    """Blood's mangled names without the "blood$" prefix and the "$hash" suffix."""
    if name.startswith("blood$"):
        name = name[len("blood$"):]
    if "$" in name:
        name = name.split("$")[0]
    return name


def prefix(name):
    """A group for a name: std.rt.pool_*, std.text, vein.Board, ..."""
    name = clean(name)
    parts = name.split(".")
    if parts[0] == "std" and len(parts) > 2 and parts[1] == "rt":
        return "std.rt." + parts[2].split("_")[0] + "_*"
    if parts[0] == "std" and len(parts) > 1:
        return "std." + parts[1].split("_")[0] + ("" if len(parts) > 2 else "*")
    if parts[0].startswith("vein"):
        return "vein." + (parts[1].split("_")[0] if len(parts) > 1 else "")
    return parts[0].split("_")[0] if parts[0].startswith("__") else parts[0][:40]


def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__)
        sys.exit(2)
    path = args[0]
    top = 25
    grep = None
    why = None
    if "--top" in args:
        top = int(args[args.index("--top") + 1])
    if "--grep" in args:
        grep = args[args.index("--grep") + 1]
    if "--why" in args:
        why = args[args.index("--why") + 1]
    m = parse(path)
    funcs = m["funcs"]
    # reachability
    roots = [idx for _, idx in m["exports"]]
    seen = set()
    parent = {}
    queue = deque(r for r in roots if r in funcs)
    for r in queue:
        seen.add(r)
    any_indirect = False
    while queue:
        f = queue.popleft()
        fn = funcs[f]
        succ = set(fn["calls"]) | set(fn["refs"])
        if fn["indirect"] and not any_indirect:
            any_indirect = True
            succ |= m["table"]
        for g in succ:
            if g in funcs and g not in seen:
                seen.add(g)
                parent[g] = f
                queue.append(g)
    total = sum(f["size"] for f in funcs.values())
    reach = sum(funcs[f]["size"] for f in seen)
    print("%s: %d bytes, %d functions with %d bytes of code; reachable from exports: %d bytes"
          % (path, m["size"], len(funcs), total, reach))
    if why:
        target = next((f for f in sorted(seen) if why in funcs[f]["name"]), None)
        if target is None:
            print("nothing reachable matches", why)
            return
        chain = [target]
        while chain[-1] in parent:
            chain.append(parent[chain[-1]])
        for f in reversed(chain):
            print("  %6d  %s" % (funcs[f]["size"], clean(funcs[f]["name"])))
        return
    groups = defaultdict(int)
    for f in funcs.values():
        groups[prefix(f["name"])] += f["size"]
    print("\nby prefix:")
    for k, v in sorted(groups.items(), key=lambda kv: -kv[1])[:top]:
        print("  %7d  %s" % (v, k))
    print("\nbiggest functions:")
    items = sorted(funcs.items(), key=lambda kv: -kv[1]["size"])
    if grep:
        items = [kv for kv in items if grep in kv[1]["name"]]
    for idx, f in items[:top]:
        print("  %7d  %s%s" % (f["size"], clean(f["name"]), "" if idx in seen else "  (unreachable)"))


if __name__ == "__main__":
    main()
