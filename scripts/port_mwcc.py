#!/usr/bin/env python3
"""CodeWarrior (MWCC) symbol demangling, printed the way llvm-cxxfilt prints Itanium names.

The decomp declares some C++ functions by their MWCC-mangled names (for example
``getHp__7PokemonCFv``) and calls them as plain C functions, while Clang emits the
definitions under Itanium names. Demangling both sides to the same text lets the
port bridge them exactly. Anything this module cannot parse raises ValueError; the
caller must then fail by name rather than guess.
"""

from __future__ import annotations

BASIC = {
    "v": "void", "b": "bool", "c": "char", "s": "short", "i": "int", "l": "long",
    "x": "long long", "f": "float", "d": "double", "r": "long double", "w": "wchar_t",
}
UNSIGNED = {"c": "unsigned char", "s": "unsigned short", "i": "unsigned int",
            "l": "unsigned long", "x": "unsigned long long"}
SPECIAL = {
    "__ct": None, "__dt": None, "__nw": "operator new", "__nwa": "operator new[]",
    "__dl": "operator delete", "__dla": "operator delete[]", "__as": "operator=",
    "__eq": "operator==", "__ne": "operator!=", "__lt": "operator<", "__gt": "operator>",
    "__le": "operator<=", "__ge": "operator>=", "__pl": "operator+", "__mi": "operator-",
    "__ml": "operator*", "__dv": "operator/", "__md": "operator%", "__apl": "operator+=",
    "__ami": "operator-=", "__amu": "operator*=", "__adv": "operator/=", "__vc": "operator[]",
    "__cl": "operator()", "__pp": "operator++", "__mm": "operator--", "__nt": "operator!",
    "__aa": "operator&&", "__oo": "operator||", "__ad": "operator&", "__or": "operator|",
    "__er": "operator^", "__co": "operator~", "__ls": "operator<<", "__rs": "operator>>",
    "__aad": "operator&=", "__aor": "operator|=", "__aer": "operator^=", "__als": "operator<<=",
    "__ars": "operator>>=", "__rf": "operator->",
}


class Type:
    """A demangled type as a base string plus declarator pieces, printed like Itanium."""

    def __init__(self, base: str, decl: str = ""):
        self.base, self.decl = base, decl

    def text(self, inner: str = "") -> str:
        d = self.decl + inner
        return f"{self.base}{d}" if not d or d[0] in "*&[(" or not self.base[-1].isalnum() else f"{self.base} {d}"


class Parser:
    def __init__(self, s: str):
        self.s, self.i = s, 0

    def peek(self) -> str:
        return self.s[self.i] if self.i < len(self.s) else ""

    def take(self, n: int = 1) -> str:
        if self.i + n > len(self.s):
            raise ValueError("truncated")
        out = self.s[self.i:self.i + n]
        self.i += n
        return out

    def number(self) -> int:
        start = self.i
        while self.peek().isdigit():
            self.i += 1
        if start == self.i:
            raise ValueError(f"expected number at {self.i}")
        return int(self.s[start:self.i])

    def name(self) -> str:
        n = self.number()
        raw = self.take(n)
        if "<" in raw:
            head, args = raw.split("<", 1)
            if not args.endswith(">"):
                raise ValueError("bad template name")
            inner = Parser(args[:-1])
            parts = []
            while inner.peek():
                parts.append(inner.type_().text())
                if inner.peek() == ",":
                    inner.take()
            raw = f"{head}<{', '.join(parts)}>"
        return raw

    def qualified(self) -> list[str]:
        if self.peek() == "Q":
            self.take()
            return [self.name() for _ in range(int(self.take()))]
        return [self.name()]

    def function_args(self) -> list[Type]:
        args = []
        while self.peek() and self.peek() != "_":
            args.append(self.type_())
        return args

    def type_(self) -> Type:
        quals = []
        while self.peek() in ("C", "V"):
            quals.append("const" if self.take() == "C" else "volatile")
        c = self.take()
        if c == "P" or c == "R":
            inner = self.type_()
            sym = "*" if c == "P" else "&"
            t = self.wrap(inner, sym)
        elif c == "U":
            k = self.take()
            if k not in UNSIGNED:
                raise ValueError(f"bad unsigned {k}")
            t = Type(UNSIGNED[k])
        elif c == "S":
            k = self.take()
            if k != "c":
                raise ValueError(f"bad signed {k}")
            t = Type("signed char")
        elif c in BASIC:
            t = Type(BASIC[c])
        elif c == "e":
            t = Type("...")
        elif c == "F":
            args = self.function_args()
            if self.take() != "_":
                raise ValueError("function type without return")
            ret = self.type_()
            t = Type(ret.text(), "\0(" + self.arglist(args) + ")")
        elif c == "A":
            n = self.number()
            if self.take() != "_":
                raise ValueError("bad array")
            elem = self.type_()
            if not elem.decl:
                t = Type(elem.base, f"\0[{n}]")
            elif elem.decl.startswith("\0["):
                t = Type(elem.base, f"\0[{n}]" + elem.decl[1:])  # int [3][4]
            else:
                raise ValueError("array of a declarator type")
        elif c == "M":
            cls = "::".join(self.qualified())
            member = self.type_()
            t = self.wrap(member, f"{cls}::*")
        elif c.isdigit() or c == "Q":
            self.i -= 1
            t = Type("::".join(self.qualified()))
        else:
            raise ValueError(f"unknown type code {c!r}")
        for q in quals:
            t = self.qualify(t, q)
        return t

    @staticmethod
    def qualify(t: Type, q: str) -> Type:
        # Itanium prints cv-qualifiers after the thing they apply to.
        if not t.decl:
            return Type(f"{t.base} {q}")
        return Type(t.base, t.decl + f" {q}")

    @staticmethod
    def wrap(inner: Type, sym: str) -> Type:
        # Declarators of function and array types wrap in parentheses:
        # void (*)(int), but float (*) [3] with a space before the bound.
        if "\0" in inner.decl:
            head, tail = inner.decl.split("\0", 1)
            if tail.startswith("["):
                tail = " " + tail
            return Type(inner.base, f"{head}\0({sym}){tail}" if not head else f"\0({head}{sym}){tail}")
        return Type(inner.base, inner.decl + sym)

    @staticmethod
    def arglist(args: list[Type]) -> str:
        if len(args) == 1 and args[0].base == "void" and not args[0].decl:
            return ""
        return ", ".join(a.text() for a in args)


def render(t: Type) -> str:
    text = t.text()
    # Markers separate declarator parts during construction; Itanium prints a space before "(".
    return text.replace(" \0", " ").replace("\0", " ").replace("  ", " ").replace(" )", ")")


def demangle(symbol: str) -> str:
    """Returns the llvm-cxxfilt text for an MWCC symbol, or raises ValueError."""
    errors = []
    start = 2 if symbol.startswith("__") else 1
    pos = symbol.find("__", start)
    while pos != -1:
        try:
            return _demangle_at(symbol, pos)
        except (ValueError, IndexError) as e:
            errors.append(str(e))
        pos = symbol.find("__", pos + 1)
    raise ValueError(f"cannot demangle {symbol}: {errors[-1] if errors else 'no separator'}")


def _demangle_at(symbol: str, pos: int) -> str:
    base, p = symbol[:pos], Parser(symbol[pos + 2:])
    scope: list[str] = []
    if p.peek() and (p.peek().isdigit() or p.peek() == "Q"):
        scope = p.qualified()
    const = False
    if p.peek() == "C":
        p.take()
        const = True
    if base in SPECIAL and SPECIAL[base] is None:
        if not scope:
            raise ValueError("constructor without class")
        cls = scope[-1].split("<", 1)[0]
        base = cls if base == "__ct" else f"~{cls}"
    elif base in SPECIAL:
        base = SPECIAL[base]
    name = "::".join(scope + [base])
    if not p.peek():
        if const:
            raise ValueError("const data")
        return name
    if p.take() != "F":
        raise ValueError("expected F")
    args = p.function_args()
    if p.peek():
        raise ValueError(f"trailing {p.s[p.i:]}")
    out = render(Type(f"{name}({Parser.arglist(args)})"))
    return out + (" const" if const else "")


if __name__ == "__main__":
    import sys
    for line in sys.argv[1:] or sys.stdin.read().split():
        try:
            print(f"{line}\t{demangle(line)}")
        except ValueError as e:
            print(f"{line}\tERROR {e}")
