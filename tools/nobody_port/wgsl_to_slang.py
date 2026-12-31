"""Offline text-only WGSL -> Slang source translator used once for the Nobody (MIT) shader port.

It never runs any of the original project's code: input files are read as plain text.
Covers the WGSL subset the project uses; anything else is rejected by the Slang compiler afterwards.
The runtime helpers it relies on live in shaders/third_party/nobody/wgsl_compat.slang.
"""
from __future__ import annotations

import re
from dataclasses import dataclass, field

TOKEN = re.compile(
    r"\s+|//[^\n]*|/\*.*?\*/"
    r"|(?P<num>0[xX][0-9a-fA-F]+[iu]?|(?:\d+\.\d*|\.\d+|\d+)(?:[eE][+-]?\d+)?[fhiu]?)"
    r"|(?P<id>[A-Za-z_][A-Za-z0-9_]*)"
    r"|(?P<op><<=|>>=|->|&&|\|\||==|!=|<=|>=|<<|>>|\+=|-=|\*=|/=|%=|&=|\|=|\^=|\+\+|--|.)",
    re.S,
)

TYPES = {"f32": "float", "i32": "int", "u32": "uint", "bool": "bool"}
for _n in "234":
    for _s, _t in (("f", "float"), ("u", "uint"), ("i", "int")):
        TYPES[f"vec{_n}{_s}"] = f"{_t}{_n}"
    for _m in "234":
        TYPES[f"mat{_n}x{_m}f"] = f"Mat{_n}x{_m}"
FUNCS = {
    "select": "pick", "fract": "frac", "inverseSqrt": "rsqrt", "mix": "lerp_w", "smoothstep": "smooth_w",
    "dpdx": "ddx", "dpdy": "ddy", "reflect": "reflect", "transpose": "transpose_w", "length": "length",
}
# WGSL identifiers that are keywords or builtins in Slang.
RESERVED = {
    "in", "out", "line", "point", "triangle", "sample", "texture", "half", "double", "linear", "precise", "shared",
    "extern", "interface", "this", "property", "vector", "matrix", "packed", "unorm", "snorm", "inline", "static",
    "pick", "This", "is", "as", "new", "try", "each", "expand", "export", "import", "module", "public", "private",
    "class", "enum", "namespace", "using", "typedef", "throws", "typename", "where", "sizeof", "func", "volatile",
    "restrict", "uniform", "const", "register", "none", "nullptr", "Array", "Optional", "string",
}
STORAGE_FORMAT = {"rgba16float": ("rgba16f", "float4"), "rgba8unorm": ("rgba8", "float4"), "r32float": ("r32f", "float"),
                  "rgba32float": ("rgba32f", "float4"), "rg32float": ("rg32f", "float2"), "r32uint": ("r32ui", "uint"),
                  "r16float": ("r16f", "float")}
SEMANTIC = {"position": "SV_Position", "vertex_index": "SV_VulkanVertexID", "instance_index": "SV_VulkanInstanceID",
            "front_facing": "SV_IsFrontFace", "global_invocation_id": "SV_DispatchThreadID",
            "local_invocation_id": "SV_GroupThreadID", "local_invocation_index": "SV_GroupIndex",
            "workgroup_id": "SV_GroupID", "frag_depth": "SV_Depth", "sample_index": "SV_SampleIndex"}


def tokenize(text: str) -> list[str]:
    out, pos = [], 0
    while pos < len(text):
        m = TOKEN.match(text, pos)
        pos = m.end()
        if m.lastgroup:
            out.append(m.group())
    return out


@dataclass
class Decl:
    kind: str  # struct | const | fn | var
    name: str
    tokens: list[str]
    attrs: list[list[str]] = field(default_factory=list)


def is_id(t: str) -> bool:
    return bool(re.match(r"[A-Za-z_]", t))


def match_close(t: list[str], i: int) -> int:
    pairs = {"(": ")", "{": "}", "[": "]"}
    o, c, depth = t[i], pairs[t[i]], 0
    while True:
        depth += (t[i] == o) - (t[i] == c)
        if depth == 0:
            return i
        i += 1


def split_decls(t: list[str]) -> list[Decl]:
    out, i, attrs = [], 0, []
    while i < len(t):
        if t[i] == ";":
            i += 1
            continue
        if t[i] == "@":
            a = [t[i + 1]]
            i += 2
            if i < len(t) and t[i] == "(":
                j = match_close(t, i)
                a += t[i + 1:j]
                i = j + 1
            attrs.append(a)
            continue
        k = t[i]
        if k in ("fn", "struct"):
            j = i
            while t[j] != "{":
                j += 1
            j = match_close(t, j)
            out.append(Decl(k, t[i + 1], t[i:j + 1], attrs))
            i = j + 1
        elif k in ("const", "var", "alias", "override"):
            j = i
            while t[j] != ";":
                j = match_close(t, j) + 1 if t[j] in "({[" else j + 1
            body, n = t[i:j], 1
            if k == "var" and body[1] == "<":
                n = body.index(">") + 1
            out.append(Decl(k, body[n], body, attrs))
            i = j + 1
        elif k in ("enable", "requires", "diagnostic"):
            while t[i] != ";":
                i += 1
        else:
            raise ValueError(f"unexpected top-level token {t[i:i + 12]}")
        attrs = []
    return out


class Emitter:
    def __init__(self, rename: dict[str, str]):
        self.rename = rename
        self.frag_out: set[str] = set()
        self.single: set[str] = set()  # storage buffers that hold one struct
        self.gpu_written: set[str] = set()  # uniforms a compute pass fills: bound as a structured buffer

    def name(self, n: str) -> str:
        n = self.rename.get(n, n)
        return n + "_" if n in RESERVED else n

    @staticmethod
    def close(t: list[str], i: int) -> int:
        """Index after a closing '>'; a '>>' token closes two template lists."""
        if t[i] == ">>":
            t[i] = ">"
            return i
        return i + 1

    # ---- types -------------------------------------------------------------------------------
    def type(self, t: list[str], i: int) -> tuple[str, int]:
        n = t[i]
        if n in TYPES:
            return TYPES[n], i + 1
        if n in ("vec2", "vec3", "vec4") and t[i + 1] == "<":
            return TYPES[t[i + 2]] + n[3], self.close(t, i + 3)
        if n == "array":
            el, j = self.type(t, i + 2)
            if t[j] == ",":
                k, depth = j + 1, 0
                while depth or t[k] not in (">", ">>"):
                    depth += (t[k] == "(") - (t[k] == ")")
                    k += 1
                size = " ".join(self.name(x) for x in t[j + 1:k] if x != ",")
                return f"Array<{el}, {size}>", self.close(t, k)
            return el, self.close(t, j)
        if n in ("texture_2d_array", "texture_2d", "texture_3d"):
            kind = {"texture_2d": "Texture2D", "texture_2d_array": "Texture2DArray", "texture_3d": "Texture3D"}[n]
            return f"{kind}<{TYPES[t[i + 2]]}4>", self.close(t, i + 3)
        if n in ("sampler", "texture_depth_2d"):
            return {"sampler": "SamplerState", "texture_depth_2d": "Texture2D<float>"}[n], i + 1
        if n == "ptr":
            j = i + 2
            while t[j] != ",":
                j += 1
            el, j = self.type(t, j + 1)
            return "inout " + el, self.close(t, j)
        if n == "atomic":
            return "Atomic<" + TYPES[t[i + 2]] + ">", self.close(t, i + 3)
        return self.name(n), i + 1

    # ---- expressions / statements ---------------------------------------------------------------
    def body(self, t: list[str]) -> list[str]:
        out: list[str] = []
        i = 0
        prev = ""
        stack: list[str] = []
        while i < len(t):
            x = t[i]
            if x == "array" and t[i + 1] == "<":
                ty, j = self.type(t, i)
                if t[j] != "(":
                    out.append(ty)
                    prev, i = ty, j
                    continue
                k = match_close(t, j)
                if k == j + 1:
                    out += [ty, "(", ")"]
                else:
                    n = ty.count("Array<")
                    out += ["{"] + self.body(t[j + 1:k]) + ["}"] if n and prev in ("=", "{", ",", "") and self._is_init(out) \
                        else ["make_array", "("] + self.body(t[j + 1:k]) + [")"]
                prev, i = ")", k + 1
                continue
            if x in ("var", "let", "const"):
                nm = self.name(t[i + 1])
                if t[i + 2] == ":":
                    ty, j = self.type(t, i + 3)
                    q = "" if x == "var" else "const "
                    out += [q + ty, nm]
                    if t[j] == ";":
                        out += ["=", "{", "}"]
                    prev, i = nm, j
                elif t[i + 3] == "array":
                    copy = list(t)
                    ty, j = self.type(copy, i + 3)
                    k = match_close(copy, j)
                    if copy[k + 1] == "[":  # indexed literal: name the table first
                        tab = nm + "_table"
                        out += ["const " + ty, tab, "=", "{"] + self.body_init(copy[j + 1:k]) + ["}", ";",
                                "var" if x == "var" else "let", nm, "=", tab]
                        t[i:k + 1] = [";"] * (k + 1 - i)  # already emitted
                        prev, i = ")", k + 1
                        continue
                    out += [("" if x == "var" else "const ") + ty, nm]
                    prev, i = nm, i + 2
                else:
                    out += ["var" if x == "var" else "let", nm]
                    prev, i = nm, i + 2
                continue
            if x == "_" and t[i + 1] == "=":
                while t[i] != ";":
                    i += 1
                i += 1
                continue
            if x == "loop":
                out += ["while", "(", "true", ")"]
                prev, i = ")", i + 1
                continue
            if x == "bitcast":
                ty, j = self.type(t, i + 2)
                f = {"f": "asfloat", "u": "asuint", "i": "asint"}[ty[0]]
                out.append(f)
                prev, i = f, j + 1
                continue
            if x in ("atomicAdd", "atomicMax", "atomicLoad", "atomicStore", "atomicOr"):
                k = match_close(t, i + 1)
                c, depth = i + 2, 0
                while c < k and (depth or t[c] != ","):
                    depth += (t[c] in "([") - (t[c] in ")]")
                    c += 1
                op = {"atomicAdd": "add", "atomicMax": "max", "atomicLoad": "load", "atomicStore": "store", "atomicOr": "or"}[x]
                out += self.body(["("] + t[i + 2:c])[1:] + [".", op, "("] + self.body(t[c + 1:k]) + [")"]
                prev, i = ")", k + 1
                continue
            if x in ("*", "&") and (prev in ("", "(", "[", "{", ",", ";", "=", "return", "+", "-", "*", "/", "<", ">", "&&", "||",
                                             "!", "==", "+=", "-=", "*=", "?", "}", "^", "|", "%", ">>", "<<", "&")):
                i += 1  # pointers become inout parameters
                continue
            if is_id(x):
                if prev == ".":
                    y = self.rename.get("." + x, x)
                    y = y + "_" if y in RESERVED else y
                elif x in ("vec2", "vec3", "vec4") and t[i + 1] == "<":
                    y, j = self.type(t, i)
                    out.append(y)
                    prev, i = y, j
                    continue
                elif x in ("u32", "i32") and t[i + 1] == "(":
                    y = "to_uint" if x == "u32" else "to_int"
                elif x in TYPES:
                    y = TYPES[x]
                    if t[i + 1] == "(" and t[i + 2] == ")":
                        out += [y, "(", "0.0" if "float" in y else "0", ")"] if not y.startswith("Mat") else [y, "(", ")"]
                        prev, i = ")", i + 3
                        continue
                elif x in FUNCS and t[i + 1] == "(" and x not in self.rename:
                    y = FUNCS[x]
                elif x in ("if", "else", "for", "while", "return", "break", "continue", "discard", "true", "false", "switch",
                           "case", "default"):
                    y = x
                else:
                    y = self.name(x)
                    if x in self.single:
                        out += [y, "[", "0", "]"]
                        prev, i = x, i + 1
                        continue
                out.append(y)
                prev = x
                i += 1
                continue
            if re.match(r"\d|\.\d", x):
                x = x.rstrip("f") if not x.startswith("0x") else x
                if x.endswith("i") :
                    x = x[:-1]
                if x.endswith("."):
                    x += "0"
            out.append(x)
            prev = x
            i += 1
        return out

    @staticmethod
    def _is_init(out: list[str]) -> bool:
        """True when the array constructor is the whole initializer of a typed declaration."""
        return bool(out) and out[-1] in ("=", "{", ",") and (out[-1] != "=" or (len(out) >= 3 and out[-3].endswith(">")))

    def params(self, t: list[str], entry: bool) -> str:
        """`t` is the token list between the parentheses."""
        out, i = [], 0
        while i < len(t):
            attrs = []
            while t[i] == "@":
                a = [t[i + 1]]
                i += 2
                if i < len(t) and t[i] == "(":
                    j = match_close(t, i)
                    a += t[i + 1:j]
                    i = j + 1
                attrs.append(a)
            nm = self.name(t[i])
            ty, i = self.type(t, i + 2)
            if ["builtin", "num_workgroups"] in attrs:
                self.group_count = nm
                i += 1 if i < len(t) else 0
                continue
            sem, q = self.semantic(attrs, False)
            out.append(f"{q}{ty} {nm}{sem}")
            if i < len(t) and t[i] == ",":
                i += 1
        return ", ".join(out)

    def semantic(self, attrs: list[list[str]], frag: bool) -> tuple[str, str]:
        sem, q = "", ""
        for a in attrs:
            if a[0] == "builtin":
                sem = " : " + SEMANTIC[a[1]]
            elif a[0] == "location":
                sem = f" : SV_Target{a[1]}" if frag else f" : TEXCOORD{a[1]}"
            elif a[0] == "interpolate":
                q = "nointerpolation " if a[1] == "flat" else q
        return sem, q

    # ---- declarations --------------------------------------------------------------------------
    def decl(self, d: Decl) -> str:
        t = list(d.tokens)
        nm = self.name(d.name)
        if d.kind == "struct":
            return self.struct(d, t, nm)
        if d.kind == "alias":
            ty, _ = self.type(t, 3)
            return f"typealias {nm} = {ty};"
        if d.kind in ("const", "override"):
            eq = t.index("=")
            if t[2] == ":":
                ty, _ = self.type(t, 3)
            elif t[eq + 1] == "array":
                ty, _ = self.type(list(t), eq + 1)
            else:
                ty = self.guess(t[eq + 1:])
            rhs = t[eq + 1:]
            if rhs[0] == "array":
                _, j = self.type(list(rhs), 0)
                if rhs[j] == "(":
                    return f"static const {ty} {nm} = " + fmt_expr(["{"] + self.body_init(rhs[j + 1:-1]) + ["}"]) + ";"
            return f"static const {ty} {nm} = " + fmt_expr(self.body(rhs)) + ";"
        if d.kind == "var":
            return self.var(d, t, nm)
        i = t.index("(")
        j = match_close(t, i)
        stage = next((a[0] for a in d.attrs if a[0] in ("compute", "vertex", "fragment")), "")
        k, ret, sem = j + 1, "void", ""
        if t[k] == "->":
            k += 1
            attrs = []
            while t[k] == "@":
                a = [t[k + 1]]
                k += 2
                if t[k] == "(":
                    e = match_close(t, k)
                    a += t[k + 1:e]
                    k = e + 1
                attrs.append(a)
            ret, k = self.type(t, k)
            sem, _ = self.semantic(attrs, stage == "fragment")
        self.group_count = ""
        head = f"{ret} {nm}({self.params(t[i + 1:j], bool(stage))}){sem}"
        if stage:
            pre = f'[shader("{stage}")]\n'
            for a in d.attrs:
                if a[0] == "workgroup_size":
                    v = [x for x in a[1:] if x != ","]
                    pre += f"[numthreads({', '.join((v + ['1', '1'])[:3])})]\n"
            head = pre + head
        body = self.body(t[k:])
        if self.group_count:
            body[1:1] = ["let", self.group_count, "=", "WorkgroupCount", "(", ")", ";"]
        return head + " " + fmt_block(body)

    def body_init(self, t: list[str]) -> list[str]:
        return self.body(["{"] + t)[1:]

    @staticmethod
    def guess(rhs: list[str]) -> str:
        x = rhs[0]
        if x in TYPES:
            return TYPES[x]
        num = next((v for v in rhs if re.match(r"\d|\.\d", v)), "")
        if num.endswith("u"):
            return "uint"
        if any(re.match(r"(\d+\.|\.\d|\d+e|\d+\.?\d*f)", v) for v in rhs):
            return "float"
        return "int"

    def struct(self, d: Decl, t: list[str], nm: str) -> str:
        i, rows = t.index("{") + 1, []
        while t[i] != "}":
            attrs = []
            while t[i] == "@":
                a = [t[i + 1]]
                i += 2
                if t[i] == "(":
                    j = match_close(t, i)
                    a += t[i + 1:j]
                    i = j + 1
                attrs.append(a)
            f = self.rename.get("." + t[i], t[i])
            f = f + "_" if f in RESERVED else f
            ty, i = self.type(t, i + 2)
            sem, q = self.semantic(attrs, d.name in self.frag_out)
            rows.append(f"    {q}{ty} {f}{sem};")
            if t[i] == ",":
                i += 1
        return f"struct {nm} {{\n" + "\n".join(rows) + "\n};"

    def var(self, d: Decl, t: list[str], nm: str) -> str:
        space, i = [], 1
        if t[1] == "<":
            j = t.index(">")
            space, i = [x for x in t[2:j] if x != ","], j + 1
        a = {x[0]: x[1] for x in d.attrs if len(x) > 1}
        ti = i + 2
        if space and space[0] in ("private", "workgroup"):
            pre = "static " if space[0] == "private" else "groupshared "
            if t[i + 1] == ":":
                ty, j = self.type(t, ti)
                init = " = " + fmt_expr(self.body(t[j + 1:])) if j < len(t) and t[j] == "=" else (" = {}" if pre[0] == "s" else "")
                return f"{pre}{ty} {nm}{init};"
            return f"{pre}{self.guess(t[i + 2:])} {nm} = " + fmt_expr(self.body(t[i + 2:])) + ";"
        bind = f"[[vk::binding({a['binding']}, {a['group']})]] "
        if space and space[0] == "uniform":
            ty, _ = self.type(t, ti)
            if d.name in self.gpu_written:
                self.single.add(d.name)
                return f"{bind}StructuredBuffer<{ty}> {nm};"
            return f"{bind}ConstantBuffer<{ty}> {nm};"
        if space and space[0] == "storage":
            ty, _ = self.type(t, ti)
            rw = "RW" if "read_write" in space else ""
            if ty.startswith("Array<") and t[-1] in (">", ">>") and "," in t[ti:]:  # fixed-size root array: bind its elements
                ty = ty[6:ty.rindex(",")]
            if t[ti] != "array":
                self.single.add(d.name)
            return f"{bind}{rw}StructuredBuffer<{ty}> {nm};"
        k = t[ti]
        el = lambda: TYPES[t[ti + 2]] + "4"  # noqa: E731
        table = {"texture_2d": "Texture2D", "texture_2d_array": "Texture2DArray", "texture_3d": "Texture3D"}
        if k in table:
            return f"{bind}{table[k]}<{el()}> {nm};"
        if k == "texture_depth_2d":
            return f"{bind}Texture2D<float> {nm};"
        if k == "sampler":
            return f"{bind}SamplerState {nm};"
        if k == "sampler_comparison":
            return f"{bind}SamplerComparisonState {nm};"
        if k.startswith("texture_storage_"):
            f, ty = STORAGE_FORMAT[t[ti + 2]]
            dim = {"2d": "RWTexture2D", "2d_array": "RWTexture2DArray", "3d": "RWTexture3D"}[k[16:]]
            return f'{bind}[[vk::image_format("{f}")]] {dim}<{ty}> {nm};'
        raise ValueError(f"unsupported resource {t}")


# ---- pretty printer ---------------------------------------------------------------------------
NO_SPACE_BEFORE = {",", ";", ")", "]", ".", "++", "--"}
NO_SPACE_AFTER = {"(", "[", ".", "!", "~"}
BINARY = {"+", "-", "*", "/", "%", "=", "==", "!=", "<", ">", "<=", ">=", "&&", "||", "<<", ">>", "&", "|", "^", "+=", "-=", "*=",
          "/=", "%=", "&=", "|=", "^=", "<<=", ">>=", "?", ":"}


def fmt_expr(toks: list[str]) -> str:
    s, prev, unary = "", "", False
    for x in toks:
        if not s:
            s = x
        elif x in NO_SPACE_BEFORE or prev in NO_SPACE_AFTER or unary:
            s += x
        elif x == "(" and (is_id(prev) or prev in (")", "]") or prev.endswith(">")) and prev not in ("if", "for", "while", "return", "switch"):
            s += x
        elif x == "[" and (is_id(prev) or prev in (")", "]")):
            s += x
        else:
            s += " " + x
        unary = x in ("-", "+") and (prev in BINARY or prev in ("", "(", "[", ",", "{", "return", ";"))
        prev = x
    return s.replace("{ }", "{}")


def wrap(line: str, indent: int, width: int = 128) -> list[str]:
    pad = "    " * indent
    out, cur, first = [], pad + line, True
    while len(cur) > width:
        cut = -1
        depth = 0
        best = None
        for i, c in enumerate(cur[:width]):
            depth += (c in "({[") - (c in ")}]")
            if i > len(pad) + 30 and c == " " and cur[i - 1] in ",;+-*/=&|<>?:":
                if best is None or depth <= best or i > width - 24:
                    best, cut = (depth, i) if best is None or depth <= best else (best, i)
        if cut < 0:
            break
        out.append(cur[:cut].rstrip())
        cur = pad + "    " + cur[cut + 1:]
        first = False
    out.append(cur)
    return out


def fmt_block(toks: list[str]) -> str:
    """Formats a braced function body with one statement per line."""
    lines: list[str] = []
    ind, cur, paren = 0, [], 0
    init = 0  # inside an initializer list

    def flush() -> None:
        nonlocal cur
        if cur:
            lines.extend(wrap(fmt_expr(cur), ind))
            cur = []

    for n, x in enumerate(toks):
        if x in "([":
            paren += 1
        elif x in ")]":
            paren -= 1
        if x == "{":
            if init or (cur and cur[-1] in ("=", ",", "(")) or paren:
                init += 1
                cur.append(x)
                continue
            cur.append(x)
            if n == 0:
                lines.append("{")
                cur = []
            else:
                if len(cur) == 2 and cur[0] == "else" and lines and lines[-1].strip() == "}":
                    lines[-1] += " else {"
                    cur = []
                elif cur[0] == "else" and lines and lines[-1].strip() == "}":
                    w = wrap(fmt_expr(cur), ind)
                    lines[-1] += " " + w[0].strip()
                    lines.extend(w[1:])
                    cur = []
                else:
                    flush()
            ind += 1
            continue
        if x == "}":
            if init:
                init -= 1
                cur.append(x)
                continue
            flush()
            ind -= 1
            lines.append("    " * ind + "}")
            continue
        cur.append(x)
        if x == ";" and paren == 0 and not init:
            flush()
    return "\n".join(lines)


def shared_key(d: Decl) -> str:
    return " ".join(["@".join(a) for a in d.attrs] + d.tokens)


def refs(d: Decl, names: set[str]) -> set[str]:
    out = set()
    for a, b in zip([""] + d.tokens, d.tokens):
        if a != "." and b in names and b != d.name:
            out.add(b)
    return out
