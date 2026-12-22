#!/usr/bin/env python3
"""Bridges guest symbols that the decomp names in two manglings.

The decomp calls some C++ functions through MWCC-mangled C declarations
(``getHp__7PokemonCFv(p)``) and some C functions through C++ declarations
(``_Z13GSgfxShutdownv``). Clang defines each once, under one name. This module
pairs every such import with its single definition by demangled text and emits
host IR thunks that adapt the CodeWarrior constructor/destructor ABI
(``__ct`` returns ``this``; ``__dt`` takes a delete flag) to Itanium's.
A pairing that is ambiguous, or whose lowered signatures cannot be adapted
exactly, is reported by name and nothing is emitted for it.
"""

from __future__ import annotations

import re
import subprocess

import port_mwcc

PREFIX = "xdg_"
ITANIUM_STRUCTOR = re.compile(r"(?:C([123])|D([012]))E")
SIG = re.compile(r"^(?P<ret>.*?)\s*\((?P<params>.*)\)$")


def parse_signature(sig: str):
    """'zeroext i16 (i32, i8 signext)' -> (('i16','zeroext'), [('i32',''), ('i8','signext')])."""
    m = SIG.match(sig.strip())
    if not m:
        raise ValueError(f"bad signature {sig!r}")

    def one(text: str):
        words = text.split()
        attrs = [w for w in words if w in ("zeroext", "signext", "noundef", "inreg", "returned")]
        types = [w for w in words if w not in attrs]
        if len(types) != 1:
            raise ValueError(f"unsupported parameter {text!r}")
        ext = "zeroext" if "zeroext" in attrs else "signext" if "signext" in attrs else ""
        return types[0], ext

    params = [p for p in (x.strip() for x in m.group("params").split(",")) if p]
    if any(p == "..." for p in params):
        raise ValueError("variadic")
    return one(m.group("ret")), [one(p) for p in params]


def plain_signature(sig: str) -> str:
    """The lowered types alone; extension attributes are compared separately by the ABI."""
    try:
        (rt, _), params = parse_signature(sig)
    except ValueError:
        return sig
    return f"{rt} ({', '.join(t for t, _ in params)})"


def int_bits(t: str) -> int | None:
    return int(t[1:]) if re.fullmatch(r"i\d+", t) else None


class Emitter:
    def __init__(self):
        self.lines: list[str] = []
        self.declared: dict[str, str] = {}
        self.n = 0

    def tmp(self) -> str:
        self.n += 1
        return f"%t{self.n}"

    def declare(self, name: str, sig) -> None:
        (rt, re_), params = sig
        ps = ", ".join(f"{t}{' ' + e if e else ''}" for t, e in params)
        self.declared[name] = f"declare {re_ + ' ' if re_ else ''}{rt} @{name}({ps})"

    def convert(self, body: list[str], value: str, src, dst) -> str:
        """Converts a value between lowered integer types the way the PowerPC ABI would."""
        (st, se), (dt, _) = src, dst
        if st == dt:
            return value
        sb, db = int_bits(st), int_bits(dt)
        if sb is None or db is None:
            raise ValueError(f"cannot adapt {st} to {dt}")
        out = self.tmp()
        if db == 1:
            # A CodeWarrior bool reads the low byte of the register.
            low = value
            if sb > 8:
                low = self.tmp()
                body.append(f"  {low} = trunc {st} {value} to i8")
            body.append(f"  {out} = icmp ne {'i8' if sb > 8 else st} {low}, 0")
        elif db < sb:
            body.append(f"  {out} = trunc {st} {value} to {dt}")
        else:
            op = "sext" if se == "signext" else "zext"
            if sb == 1:
                op = "zext"
            elif not se:
                raise ValueError(f"widening {st} without extension attribute")
            body.append(f"  {out} = {op} {st} {value} to {dt}")
        return out

    def thunk(self, name: str, sig, calls) -> None:
        """calls: list of (target, target_sig, args, cond) evaluated in order; see bridge()."""
        (rt, rext), params = sig
        args = [f"%a{i}" for i in range(len(params))]
        head = ", ".join(f"{t}{' ' + e if e else ''} {a}" for (t, e), a in zip(params, args))
        body = [f"define {rext + ' ' if rext else ''}{rt} @{name}({head}) {{"]
        result = calls(self, body, args, params)
        if rt == "void":
            body.append("  ret void")
        else:
            body.append(f"  ret {rt} {result}")
        body.append("}")
        self.lines += body

    def call(self, body, target: str, target_sig, values: list[tuple[str, tuple]]) -> str | None:
        (rt, _), params = target_sig
        if len(values) != len(params):
            raise ValueError(f"{target}: {len(values)} arguments for {len(params)} parameters")
        conv = [self.convert(body, v, src, p) for (v, src), p in zip(values, params)]
        ps = ", ".join(f"{t}{' ' + e if e else ''} {c}" for (t, e), c in zip(params, conv))
        if rt == "void":
            body.append(f"  call void @{target}({ps})")
            return None
        out = self.tmp()
        body.append(f"  {out} = call {rt} @{target}({ps})")
        return out


def demangle_itanium(names: list[str], cxxfilt: str) -> dict[str, str]:
    raw = [n[len(PREFIX):] for n in names]
    # -n: keep the leading underscore of _Z names (macOS strips one by default).
    out = subprocess.run([cxxfilt, "-n"], input="\n".join(raw), capture_output=True, text=True, check=True).stdout
    return {n: d for n, r, d in zip(names, raw, out.splitlines()) if d != r}


def canonical(names: list[str], cxxfilt: str) -> dict[str, tuple[str, str]]:
    """Maps xdg_ names to (scheme, demangled text); scheme is itanium, mwcc or c."""
    itanium = [n for n in names if n[len(PREFIX):].startswith("_Z")]
    result = {n: ("itanium", d) for n, d in demangle_itanium(itanium, cxxfilt).items()}
    for n in names:
        if n in result:
            continue
        raw = n[len(PREFIX):]
        if "__" in raw[1:] and not raw.startswith("_Z"):
            try:
                result[n] = ("mwcc", port_mwcc.demangle(raw))
                continue
            except ValueError:
                pass
        result[n] = ("c", raw)
    return result


def free_function_base(text: str) -> str | None:
    """'GSgfxShutdown()' -> 'GSgfxShutdown'; None for members, operators and templates."""
    m = re.fullmatch(r"([A-Za-z_]\w*)\(.*\)", text)
    return m.group(1) if m else None


def structor(name: str, scheme: str, text: str):
    """Returns ('ct'|'dt', variant) for constructors and destructors."""
    raw = name[len(PREFIX):]
    if scheme == "mwcc":
        if raw.startswith("__ct__"):
            return "ct", None
        if raw.startswith("__dt__"):
            return "dt", None
        return None
    if scheme == "itanium" and re.search(r"::~?(\w+)\(.*\)$", text):
        cls = re.search(r"(?:^|::)(\w+)::(~?)(\w+)\(", text)
        if cls and cls.group(1) == cls.group(3):
            m = ITANIUM_STRUCTOR.search(raw)
            if m:
                return ("ct", m.group(1)) if m.group(1) else ("dt", m.group(2))
    return None


def bridge(imports: dict[str, str], definitions: dict[str, str], cxxfilt: str):
    """imports/definitions map xdg_ names to lowered signature strings.

    An empty signature marks data. Returns (ir_text, bridged {import: [targets]},
    aliases {import: definition} for data, problems {import: reason}).
    """
    names = sorted(set(imports) | set(definitions))
    canon = canonical(names, cxxfilt)
    by_text: dict[str, list[str]] = {}
    c_by_name: dict[str, str] = {}
    for n in definitions:
        scheme, text = canon[n]
        by_text.setdefault(text, []).append(n)
        if scheme == "c":
            c_by_name[text] = n
    em = Emitter()
    bridged, aliases, problems = {}, {}, {}
    for imp in sorted(imports):
        scheme, text = canon[imp]
        if scheme == "c":
            continue
        cands = [d for d in by_text.get(text, []) if d != imp]
        if not cands and scheme == "itanium":
            base = free_function_base(text)
            if base and base in c_by_name:
                cands = [c_by_name[base]]
        if not cands:
            continue
        if not imports[imp] or any(not definitions[d] for d in cands):
            data = [d for d in cands if not definitions[d]]
            if imports[imp] or len(cands) != 1 or len(data) != 1:
                problems[imp] = f"data/function mismatch with {cands}"
            else:
                aliases[imp] = data[0]
            continue
        try:
            isig = parse_signature(imports[imp])
            sigs = {d: parse_signature(definitions[d]) for d in cands}
            kind = structor(imp, scheme, text)
            targets = adapt(em, imp, isig, kind, cands, sigs, canon)
            bridged[imp] = targets
        except ValueError as e:
            problems[imp] = str(e)
    for target in sorted({t for ts in bridged.values() for t in ts}):
        em.declare(target, parse_signature(definitions[target]))
    ir = ["; Generated by scripts/port_link.py. Thunks between MWCC and Itanium guest names.", ""]
    ir += sorted(em.declared.values()) + [""] + em.lines
    return "\n".join(ir) + "\n", bridged, aliases, problems


def adapt(em: Emitter, imp: str, isig, kind, cands: list[str], sigs, canon) -> list[str]:
    def variant(d):
        return structor(d, canon[d][0], canon[d][1])

    if kind and kind[0] == "ct":
        if canon[imp][0] == "mwcc":
            pick = [d for d in cands if variant(d) == ("ct", "1")] or [d for d in cands if variant(d) == ("ct", "2")]
        else:
            pick = [d for d in cands if variant(d) == ("ct", None)]
        if len(pick) != 1:
            raise ValueError(f"constructor candidates {cands}")
        target = pick[0]
        tsig = sigs[target]

        def body(em, b, args, params):
            r = em.call(b, target, tsig, list(zip(args, params)))
            if isig[0][0] == "void":
                return None
            if canon[imp][0] == "mwcc":
                return args[0]  # __ct returns this
            if r is None:
                raise ValueError("constructor result")
            return r
        em.thunk(imp, isig, body)
        return [target]

    if kind and kind[0] == "dt":
        if canon[imp][0] == "mwcc":
            # __dt__X(this, s16 flag): flag > 0 also frees the object.
            complete = [d for d in cands if variant(d) == ("dt", "1")] or [d for d in cands if variant(d) == ("dt", "2")]
            deleting = [d for d in cands if variant(d) == ("dt", "0")]
            if len(complete) != 1 or len(deleting) > 1:
                raise ValueError(f"destructor candidates {cands}")
            if len(isig[1]) != 2:
                raise ValueError("MWCC destructor without delete flag")
            c = complete[0]
            d = deleting[0] if deleting else None

            def body(em, b, args, params):
                flag = em.convert(b, args[1], params[1], ("i32", ""))  # sign-extended s16
                pos = em.tmp()
                b.append(f"  {pos} = icmp sgt i32 {flag}, 0")
                b.append(f"  br i1 {pos}, label %del, label %keep")
                b.append("del:")
                if d:
                    em.call(b, d, sigs[d], [(args[0], params[0])])
                else:
                    em.call(b, c, sigs[c], [(args[0], params[0])])
                    em.declared.setdefault(f"{PREFIX}_ZdlPv", f"declare void @{PREFIX}_ZdlPv(i32)")
                    b.append(f"  call void @{PREFIX}_ZdlPv(i32 {args[0]})")
                b.append("  br label %done")
                b.append("keep:")
                em.call(b, c, sigs[c], [(args[0], params[0])])
                b.append("  br label %done")
                b.append("done:")
                return args[0] if isig[0][0] != "void" else None
            if isig[1][1][0] not in ("i16", "i32"):
                raise ValueError(f"delete flag type {isig[1][1]}")
            em.thunk(imp, isig, body)
            return [c] + ([d] if d else [])
        # Itanium destructor import defined as an MWCC __dt with a delete flag.
        if len(cands) != 1 or variant(cands[0]) != ("dt", None):
            raise ValueError(f"destructor candidates {cands}")
        target = cands[0]
        tsig = sigs[target]
        flag = {"0": "1", "1": "0", "2": "0"}[kind[1]]

        def body(em, b, args, params):
            fp = tsig[1][1]
            em.call(b, target, tsig, [(args[0], params[0]), (flag, (fp[0], ""))])
            return None
        if isig[0][0] != "void":
            raise ValueError("Itanium destructor with a result")
        em.thunk(imp, isig, body)
        return [target]

    if len(cands) != 1:
        raise ValueError(f"ambiguous definitions {cands}")
    target = cands[0]
    tsig = sigs[target]

    def body(em, b, args, params):
        r = em.call(b, target, tsig, list(zip(args, params)))
        if isig[0][0] == "void":
            return None
        if r is None:
            raise ValueError("void definition for a valued import")
        return em.convert(b, r, tsig[0], isig[0])
    em.thunk(imp, isig, body)
    return [target]
