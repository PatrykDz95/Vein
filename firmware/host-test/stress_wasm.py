#!/usr/bin/env python3
"""Small WebAssembly modules that push the interpreter's C stack, for the board tests.

    stress_wasm.py straight N OUT.wasm     vein_main runs N additions with no call, loop or branch
    stress_wasm.py recurse DEPTH NEST OUT.wasm
                                           recurses DEPTH calls deep, then calls a function NEST
                                           blocks deep for the first time (compiling it there)

    stress_wasm.py nested N OUT.wasm       vein_main has N blocks inside one another, which wasm3 recurses
                                           into when it compiles it; returns 7

    stress_wasm.py badload OUT.wasm        has a data segment past the end of its memory, so it parses
                                           but fails to load

    stress_wasm.py touch ADDR OUT.wasm     stores to and loads from byte ADDR of its 64 KB page, then asks
                                           for another page: returns 1 if it got one, 0 if refused

    stress_wasm.py locals N OUT.wasm       vein_main has N locals: too many for wasm3 to compile when
                                           N is past its stack height limit

    stress_wasm.py pwm PIN LOWEST OUT.wasm sets PIN to PWM, fully on, at LOWEST Hz to 100 kHz and then off;
                                           returns 0, or the first frequency the board refused
    stress_wasm.py kinds N WHAT OUT.wasm   uses N or so kinds of operations, then one more that nothing before
                                           it did: a `select` (returns 5) or the `copy` of a local (15)
    stress_wasm.py chatter OUT.wasm        says "vein: still here" twice a second, without end

Each must end with a result, "out of C stack" or a return, never a crash. (chatter apart.) (From the review of
vein-runner 0.3.0, which found both overran the C stack before the checks were added.)
"""
import sys


def leb(n):
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def sleb(n):
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if (n == 0 and not (b & 0x40)) or (n == -1 and (b & 0x40)):
            out.append(b)
            return bytes(out)
        out.append(b | 0x80)


def sec(sid, payload):
    return bytes([sid]) + leb(len(payload)) + payload


def vec(items):
    return leb(len(items)) + b"".join(items)


def name(s):
    return leb(len(s)) + s.encode()


def module(types, funcs, bodies):
    mem = vec([b"\x00" + leb(1)])
    exports = vec([name("vein_main") + b"\x00" + leb(0), name("memory") + b"\x02" + leb(0)])
    code = vec([leb(len(b)) + b for b in bodies])
    return (b"\x00asm\x01\x00\x00\x00" + sec(1, types) + sec(3, funcs) + sec(5, mem) + sec(7, exports)
            + sec(10, code))


def badload():
    types = vec([b"\x60" + vec([]) + vec([b"\x7f"])])
    body = vec([]) + b"\x41\x00\x0b"
    data = sec(11, vec([b"\x00\x41" + sleb(70000) + b"\x0b" + leb(4) + b"vein"]))  # memory is 64 KiB
    return module(types, vec([leb(0)]), [body]) + data


def touch(addr):
    types = vec([b"\x60" + vec([]) + vec([b"\x7f"])])
    body = vec([]) + b"\x41" + sleb(addr) + b"\x41\x2a\x3a\x00\x00"      # mem[addr] = 42
    body += b"\x41" + sleb(addr) + b"\x2d\x00\x00\x1a"                    # load it back, drop
    body += b"\x41\x01\x40\x00\x41\x7f\x47\x0b"                         # memory.grow(1) != -1
    return module(types, vec([leb(0)]), [body])


def many_locals(n):
    types = vec([b"\x60" + vec([]) + vec([b"\x7f"])])
    return module(types, vec([leb(0)]), [vec([leb(n) + b"\x7f"]) + b"\x20\x00\x0b"])


def pwm(pin, lowest):
    none_i32, pwm_sig = b"\x60" + vec([]) + vec([b"\x7f"]), b"\x60" + vec([b"\x7f"] * 3) + vec([b"\x7f"])
    imports = vec([name("env") + name("vein_board_pwm") + b"\x00" + leb(1)])
    body = bytearray(vec([]))
    for hz in (lowest, 50, 1000, 2500, 5000, 20000, 25000, 40000, 100000, 0):
        body += b"\x41" + sleb(pin) + b"\x41" + sleb(hz) + b"\x41" + sleb(65535) + b"\x10\x00"
        body += b"\x04\x40\x41" + sleb(hz) + b"\x0f\x0b"  # if it did not return 0: return hz
    body += b"\x41\x00\x0b"
    exports = vec([name("vein_main") + b"\x00" + leb(1), name("memory") + b"\x02" + leb(0)])
    return (b"\x00asm\x01\x00\x00\x00" + sec(1, vec([none_i32, pwm_sig])) + sec(2, imports) + sec(3, vec([leb(0)]))
            + sec(5, vec([b"\x00" + leb(1)])) + sec(7, exports) + sec(10, vec([leb(len(body)) + bytes(body)])))


def kinds(n, what):
    """Two locals of each type (0-7) and one of each to write to (8-11); a statement for each way to do each thing."""
    i32, i64, f32, f64 = range(4)
    negate = b"\x67\x79\x8c\x9a"
    get, put, drop = lambda i: b"\x20" + leb(i), lambda i: b"\x21" + leb(i), b"\x1a"
    binary = ((i32, range(0x6A, 0x79), i32), (i64, range(0x7C, 0x8B), i64), (f32, range(0x92, 0x99), f32), (f64, range(0xA0, 0xA7), f64),
              (i32, range(0x46, 0x50), i32), (i64, range(0x51, 0x5B), i32), (f32, range(0x5B, 0x61), i32), (f64, range(0x61, 0x67), i32))
    unary = ((i32, (0x45, 0x67, 0x68, 0x69)), (i64, (0x50, 0x79, 0x7A, 0x7B)), (f32, range(0x8B, 0x92)), (f64, range(0x99, 0xA0)))
    statements = []
    for t, codes, result in binary:
        a, b = get(2 * t), get(2 * t + 1)
        no = negate[t:t + 1]
        for code in codes:
            for operands in (a + b, a + b + no, a + no + b):
                for sink in (drop, put(8 + result)):
                    statements.append(operands + bytes([code]) + sink)
    for t, codes in unary:
        for code in codes:
            for operand in (get(2 * t), get(2 * t) + negate[t:t + 1]):
                statements.append(operand + bytes([code]) + drop)
    statements = [s for i in range(7) for s in statements[i::7]]
    # The locals hold no zero, or a division would end it.
    start = b"\x41\x07\x21\x00\x41\x03\x21\x01\x20\x00\xad\x21\x02\x20\x01\xad\x21\x03"
    types = [b"\x7f", b"\x7e", b"\x7d", b"\x7c"]
    fill = vec([b"\x02" + t for t in types] + [b"\x01" + t for t in types]) + start + b"".join(statements[:n]) + b"\x0b"
    if what == "select":
        last = vec([]) + b"\x20\x00\x20\x01\x20\x02\x1b\x0b"
        main = vec([]) + b"\x10\x01\x41\x05\x41\x06\x41\x01\x10\x02\x0b"
        bodies, takes = [main, fill, last], b"\x7f" * 3
    else:
        twice = b"\x02\x40\x20\x00\x20\x00\x7c\x21\x00\x0b"  # in a block, with the old value still wanted outside it
        first = vec([]) + twice + b"\x20\x00\x20\x00\x7c\xa7\x0b"
        last = vec([]) + b"\x20\x00" + twice + b"\x20\x00\x7c\xa7\x0b"
        arg = b"\x20\x00\xad"
        main = vec([b"\x01\x7f"]) + b"\x41\x05\x21\x00" + arg + b"\x10\x02\x1a\x10\x01" + arg + b"\x10\x03\x0b"
        bodies, takes = [main, fill, first, last], b"\x7e"
    signatures = vec([b"\x60" + vec([]) + vec([b"\x7f"]), b"\x60" + vec([]) + vec([]), b"\x60" + leb(len(takes)) + takes + vec([b"\x7f"])])
    return module(signatures, vec([leb(min(i, 2)) for i in range(len(bodies))]), bodies)


def chatter():
    text = b"vein: still here"
    types = vec([b"\x60" + vec([]) + vec([b"\x7f"]), b"\x60" + vec([b"\x7f"] * 2) + vec([]), b"\x60" + vec([b"\x7e"]) + vec([])])
    imports = vec([name("env") + name("vein_board_log") + b"\x00" + leb(1), name("env") + name("vein_board_sleep_us") + b"\x00" + leb(2)])
    body = vec([]) + b"\x03\x40" + b"\x41\x00\x41" + sleb(len(text)) + b"\x10\x00" + b"\x42" + sleb(500000) + b"\x10\x01" + b"\x0c\x00\x0b\x41\x00\x0b"
    exports = vec([name("vein_main") + b"\x00" + leb(2), name("memory") + b"\x02" + leb(0)])
    return (b"\x00asm\x01\x00\x00\x00" + sec(1, types) + sec(2, imports) + sec(3, vec([leb(0)])) + sec(5, vec([b"\x00" + leb(1)]))
            + sec(7, exports) + sec(10, vec([leb(len(body)) + body])) + sec(11, vec([b"\x00\x41\x00\x0b" + name(text.decode())])))


def straight(n):
    types = vec([b"\x60" + vec([]) + vec([b"\x7f"])])
    body = bytearray(vec([leb(2) + b"\x7f"]))
    for i in range(n):
        body += b"\x20\x00" + b"\x41" + sleb(i & 63) + b"\x6a" + b"\x21\x00"  # l0 = l0 + c
    body += b"\x20\x00\x0b"
    return module(types, vec([leb(0)]), [bytes(body)])


def nested(n):
    types = vec([b"\x60" + vec([]) + vec([b"\x7f"])])
    body = vec([leb(1) + b"\x7f"]) + b"\x02\x40" * n + b"\x20\x00\x0d\x00" + b"\x0b" * n + b"\x41\x07\x0b"
    return module(types, vec([leb(0)]), [body])


def recurse(depth, nest):
    types = vec([b"\x60" + vec([]) + vec([b"\x7f"]), b"\x60" + vec([b"\x7f"]) + vec([b"\x7f"])])
    main = vec([]) + b"\x41" + sleb(depth) + b"\x10\x01\x0b"
    # rec(n) = n == 0 ? leaf() : rec(n - 1)
    rec = vec([]) + b"\x20\x00\x45\x04\x7f\x10\x02\x05\x20\x00\x41\x01\x6b\x10\x01\x0b\x0b"
    leaf = bytearray(vec([leb(1) + b"\x7f"]))
    leaf += b"\x02\x40" * nest + b"\x20\x00\x0d\x00" + b"\x0b" * nest + b"\x41\x07\x0b"
    return module(types, vec([leb(0), leb(1), leb(0)]), [main, rec, bytes(leaf)])


if __name__ == "__main__":
    if sys.argv[1] == "badload":
        data, out = badload(), sys.argv[2]
    elif sys.argv[1] == "pwm":
        data, out = pwm(int(sys.argv[2]), int(sys.argv[3])), sys.argv[4]
    elif sys.argv[1] == "kinds":
        data, out = kinds(int(sys.argv[2]), sys.argv[3]), sys.argv[4]
    elif sys.argv[1] == "chatter":
        data, out = chatter(), sys.argv[2]
    elif sys.argv[1] == "touch":
        data, out = touch(int(sys.argv[2])), sys.argv[3]
    elif sys.argv[1] == "locals":
        data, out = many_locals(int(sys.argv[2])), sys.argv[3]
    elif sys.argv[1] == "nested":
        data, out = nested(int(sys.argv[2])), sys.argv[3]
    elif sys.argv[1] == "straight":
        data, out = straight(int(sys.argv[2])), sys.argv[3]
    else:
        data, out = recurse(int(sys.argv[2]), int(sys.argv[3])), sys.argv[4]
    with open(out, "wb") as f:
        f.write(data)
