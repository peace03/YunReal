"""Which places of the sources of Nobody (MIT) hold numbers of the 58-year-old skin besides its tables, and what a new person gets there."""
import base64
import json
import re

import numpy as np

import skin_tables

# [file, [[old text, new text], ...]]: hand-made corrections for his portraits, his lines, his strengths.
CLEAR = {
    "doku/deri.ts": [
        ["b.mel * (tn.mel?.[ad as Ad] ?? 1), b.kan * (tn.kan?.[ad as Ad] ?? 1)", "1, 1"],  # base colour comes from the measured grid alone
        ["mel += (dud[9] - mel) * zar; kan += (dud[10] - kan) * zar;", "mel += (LIP_MEL - mel) * zar; kan += (LIP_KAN - kan) * zar;"],
        ["Math.max(Math.log(0.014), ", "Math.max(Math.log(0.003), "], ["Math.max(Math.log(0.026), ", "Math.max(Math.log(0.004), "],
        ["if (z < 10 || x < 0) return [1, 1, 1];", "if (z < 1e9) return [1, 1, 1];"],
        ["* 0.65 * al;", "* 0 * al;"], ["(0.8 - 0.15 * icK) * al + 0.28 * dis;", "0 * al + 0 * dis;"], ["okE += 0.1 * altta(u, t)[0];", ""],
        ["0.009 * kz, 0.024 * al * pn,", "0.002 * kz, 0.005 * al * pn,"], ["=> s + a * w[ADLAR.indexOf(ad)], 0)", "=> s + 0.35 * a * w[ADLAR.indexOf(ad)], 0)"],
        ["of KIZARIK) s += a *", "of KIZARIK) s += 0.3 * a *"],
        ["mel *= Math.exp(-z * (0.28 + 0.17 * w)); kan *= Math.exp(z * (0.8 - 0.15 * w));", ""],
        ["const boyunH = ogr ? boyunAc() : null, boyunP = (u: number, t: number): number => {", "const boyunH = ogr ? boyunAc() : null, boyunP = (u: number, t: number): number => 0.15 * boyunQ(u, t), boyunQ = (u: number, t: number): number => {"],
        ["iW, iD0 * y75.D0, 0.6,", "iW, 0.2 * iD0 * y75.D0, 0.6,"],
    ],
    "doku/ogrencikur.ts": [["(0.115 - gm) / 0.05", "(0 - gm) / 0.05"], ["sr = guc + (1 - guc) *", "sr = 1 + 0 * (1 - guc) *"]],
    "doku/harita.wgsl": [["const KATM = 0.8;", "const KATM = 0.0;"]],
    "doku/parlak.ts": [],
    "doku/kirisik.ts": [
        ["ud = k.erkek ? 1 : 2, m = y.mm", "ud = 0.3, m = y.mm"],
        ["if (surekli) for (let i = 0; i < 46; i++) {", "if (surekli) for (let i = 0; i < 0; i++) {"],
        ["i < (olculu ? 8 : hedef ? 60 : 30)", "i < 0"],
        ["for (let i = 0; i < 3; i++) { /* aral", "for (let i = 0; i < 0; i++) { /* aral"], ["for (let i = 0; i < 5; i++) { const d = 14", "for (let i = 0; i < 0; i++) { const d = 14"],
        ["surekli ? 0.26 : yan", "surekli ? 0.02 : yan"], ["for (let i = 0; i < 10; i++) { const b = [66", "for (let i = 0; i < 0; i++) { const b = [66"],
        ["ekle(seyrek, t[0] * (1 + 1.4 * kc), t[1] *", "ekle(seyrek, t[0] * (1 + 1.4 * kc), 0.12 * t[1] *"], ["(0.03 + 0.07 * r()) * (1 - kc), 0.28", "0.2 * (0.03 + 0.07 * r()) * (1 - kc), 0.28"],
        ["0.55, 0.06 + 0.05 * r(), t[0] * 0.4", "0.55, 0.01 + 0.01 * r(), t[0] * 0.4"],
    ],
}
# gloss, oil film, share of measured relief, mosaic depth in mm: one mild set, since the pictures only show gloss where the lamps are
GLOSS = dict(alin=[1.4, 0.3, 1, 0.008], kasarasi=[1.1, 0.1, 1, 0.008], sakak=[1, 0.05, 1, 0.008], gozalti=[1, 0, 1, 0.006], kapak=[1, 0, 1, 0.006], kazayagi=[1, 0, 1, 0.007],
             burunsirti=[1.5, 0.25, 1, 0.009], burunucu=[1.6, 0.25, 1, 0.01], burunkanadi=[1, 0.05, 1, 0.01], elmacik=[1.5, 0.25, 1, 0.009], yanak=[1.25, 0.15, 1, 0.009],
             oluk=[1, 0, 1, 0.007], ustdudak=[1, 0, 1, 0.006], cene=[1.35, 0.15, 1, 0.009])


def shader_tables(src):
    """Tables inside the shaders, measured on portraits of the 58-year-old: relief of the temple, light and colour of the ears, colour grid
    and 840 fine strokes of the neck, marks of the ears. They are laid over any skin, so a new person gets neutral ones of the same size."""
    word = lambda name, value: lambda text: re.sub(r"(const %s = array<u32, \d+>\()([^)]*)\)" % name, lambda m: m[1] + ", ".join([f"{value}u"] * len(m[2].split(","))) + ")", text)  # noqa: E731
    ear = 36 | 9 << 6 | 15 << 11
    ear |= ear << 16
    changed = {}
    for file, tables in {"doku/sakak.wgsl": [("SKM", sum(15 << 5 * k for k in range(6)))], "cizici/kulak.wgsl": [(n, ear) for n in ("KULS", "KUL5", "KULR")]}.items():
        for line in (src / file).read_text(encoding="utf-8").replace("\r\n", "\n").split("\n"):
            new = line
            for name, value in tables:
                new = word(name, value)(new)
            if new != line:
                changed.setdefault(file, []).append([line, new])
    line = next(v for v in (src / "cizici/boyun.ts").read_text(encoding="utf-8").replace("\r\n", "\n").split("\n") if v.startswith("  58: ["))
    _, grid, _, strokes, _ = line.split("'")
    b64 = lambda a: base64.b64encode(a.tobytes()).decode().rstrip("=")  # noqa: E731
    raw = lambda text: base64.b64decode(text + "=" * (-len(text) % 4))  # noqa: E731
    flat = np.full(len(raw(grid)) // 2, 32 | 15 << 6 | 15 << 11, "<u2")
    atoms = np.frombuffer(raw(strokes), "<u4") & 0x7FFFFFF | 16 << 27  # strength 0
    changed["cizici/boyun.ts"] = [[line, line.replace(grid, b64(flat)).replace(strokes, b64(atoms.astype("<u4")))]]
    text = (src / "doku/kulakiz.ts").read_text(encoding="utf-8")
    old = "  58: '" + text.split("  58: '")[1].split("'")[0] + "'"
    changed["doku/kulakiz.ts"] = [[old, "  58: ''"]]
    return changed


def write(tables, src, who, maps, patch):
    T, n = skin_tables.build(maps, who)
    neck = T.pop("neck")
    old = (src / "doku/boyunharita.ts").read_text(encoding="utf-8")
    T["doku/boyunharita.ts"] = re.sub(r"export const BOYUN_EGRI[^\n]*\n", lambda _: neck, old)  # the direction of the neck skin stays
    for name, text in T.items():
        (tables / name).parent.mkdir(parents=True, exist_ok=True)
        (tables / name).write_text(text, encoding="utf-8")
    clear = json.loads(json.dumps(CLEAR)) | shader_tables(src)
    clear["doku/deri.ts"].append(["const ayar = (yas: number): ArrayBuffer => {", "const ayar = (_: number): ArrayBuffer => { const yas = %g;" % who["age"]])
    lip = [n["lip"][0] * who["lip_gain"][0], n["lip"][1] * who["lip_gain"][1]]
    clear["doku/deri.ts"][1][1] = clear["doku/deri.ts"][1][1].replace("LIP_MEL", "%.3f" % (1.08 * lip[1])).replace("LIP_KAN", "%.3f" % (4.7 * lip[0]))
    text = (src / "doku/parlak.ts").read_text(encoding="utf-8")
    a = text.index("export const PARLAK_ADAM")
    old_gloss = text[a:text.index("\n};", a) + 3]
    clear["doku/parlak.ts"] = [[old_gloss.replace("\r\n", "\n"), "export const PARLAK_ADAM: Partial<Record<Ad, Parlak>> = %s;" % json.dumps(GLOSS)]]
    for name in ("FILM_YER", "KURU_YER"):
        line = next(v for v in text.splitlines() if v.startswith(f"export const {name}"))
        clear["doku/parlak.ts"].append([line, line[:line.index(" = ")] + " = [];"])
    row = dict(cil=0, cilKoyu=1.4, alaca=0.2, ortak=0.4, benek=0.05, capraz=0.3, yagInce=0.5, leke2=0.12, kapak=[1, 0.5, 0.8], kuru=0.12, gozenek=0.3, kubbe=0.02, kubRenk=0.01, kubYag=1.0,
               yag={}, dudak=[round(float(lip[0]), 3), round(float(lip[1]), 3), 0.85], nokta=[], leke=0, iz=0, yara=False, sakakDamari=0)
    ten = (src / "doku/ten.ts").read_text(encoding="utf-8")
    line = next(v for v in ten.splitlines() if v.startswith("  adam: {"))
    clear["doku/ten.ts"] = [[line, "  adam: { ogrenci: 1, hucre: 1, kulak: 1, parlak: PARLAK_ADAM, renk: RENK_ADAM, renk2: RENK2_ADAM, sozluk: SOZLUK_ADAM, sozlukGuc: 1, yonler: YON2_ADAM, %s }," % json.dumps(row)[1:-1]]]
    for name, pairs in clear.items():
        patch(tables, name, pairs)
    kisi = tables / "sozlesme/kisi.ts.patch.json"
    text = kisi.read_text(encoding="utf-8")
    text = re.sub(r"melanin: [\d.]+, kan: [\d.]+, oksijen: [\d.]+(\"\]?\s*\]?\s*\]?\s*)$", lambda m: "melanin: %.5f, kan: %.5f, oksijen: 0.75%s" % (n["melanin"], n["blood"], m.group(1)), text)
    kisi.write_text(text, encoding="utf-8")
    # iris: ring colours of the picture against the white of the eye, whose reflectance is taken as 0.55
    k = 0.55 / np.mean(n["white"])
    main, collar = n["rings"][3] * k, n["rings"][1] * k
    iris = dict(ana=main.round(4).tolist(), halka=collar.round(4).tolist(), halkaPay=0.8, halkaBas=0.1, icKoyu=0.5, dis=0.88, disEn=1.35, lif=0.55, ton=[1, 1, 1], doygun=1.0)
    print("iris", iris["ana"], iris["halka"])
    text = (src / "goz/kisilik.ts").read_text(encoding="utf-8").replace("\r\n", "\n")
    old = "GRI_YESIL" + text.split("export const GRI_YESIL")[1].split("};")[0] + "};"  # the page and its worker both start from this one
    patch(tables, "goz/kisilik.ts", [[old, "GRI_YESIL: Iris = %s;" % json.dumps(iris)],
                                      ["ak: kadin ? 1.04 : 1, damar: kadin ? 0.6 : 1, limbus: kadin ? 0.42 : 0.62,", "ak: 1.04, damar: 0.45, limbus: 0.42,"]])
