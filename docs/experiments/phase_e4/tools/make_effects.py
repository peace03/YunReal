# Item 214 (Phase E4): authors the three Effekseer spike effects from scratch (no sample asset is
# used) as editor XML projects, writes their procedural textures, and converts them with the
# Effekseer 1.80.8 editor's command line (`Effekseer.exe -cui -in <xml> -o <efkefc> -e <efk>`).
#   python -I docs/experiments/phase_e4/tools/make_effects.py --editor <path to Effekseer.exe>
# Output: docs/experiments/phase_e4/effects/{*.efkproj.xml, *.efkefc, *.efk, tex/*.png}
# Units: 1 = 1 m, times in frames of 1/60 s (Effekseer's update step), colours 0..255.
import argparse
import math
import os
import subprocess
import sys

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(os.path.dirname(HERE), "effects")


def soft_dot(path, n=64):
    im = Image.new("RGBA", (n, n))
    px = im.load()
    for y in range(n):
        for x in range(n):
            r = math.hypot((x + 0.5) / n * 2 - 1, (y + 0.5) / n * 2 - 1)
            a = max(0.0, 1.0 - r) ** 2.2
            px[x, y] = (255, 255, 255, round(a * 255))
    im.save(path)


def strip(path, w=16, h=64):
    """Ribbon / track texture: opaque centre line fading to the left / right edges (U axis)."""
    im = Image.new("RGBA", (w, h))
    px = im.load()
    for y in range(h):
        for x in range(w):
            u = (x + 0.5) / w * 2 - 1
            a = max(0.0, 1.0 - abs(u)) ** 1.6
            px[x, y] = (255, 255, 255, round(a * 255))
    im.save(path)


def rnd(c, lo=None, hi=None):
    lo = c if lo is None else lo
    hi = c if hi is None else hi
    return f"<Center>{c}</Center><Max>{hi}</Max><Min>{lo}</Min>"


def vec(**axes):
    return "".join(f"<{k}>{v}</{k}>" for k, v in axes.items())


def color(r, g, b, a):
    return f"<R>{rnd(r)}</R><G>{rnd(g)}</G><B>{rnd(b)}</B><A>{rnd(a)}</A>"


def easing_color(start, end):
    """DrawingValues/ColorAll (StandardColor) easing from start to end over the particle life."""
    return f"<ColorAll><Type>2</Type><Easing><Start>{start}</Start><End>{end}</End></Easing></ColorAll>"


def node(name, inner, children=""):
    return f"<Node><Name>{name}</Name>{inner}<Children>{children}</Children></Node>"


def project(children, end_frame):
    return ("<EffekseerProject><Root><Name>Root</Name><Children>" + children + "</Children></Root>"
            f"<ToolVersion>1.80.8</ToolVersion><Version>3</Version><StartFrame>0</StartFrame>"
            f"<EndFrame>{end_frame}</EndFrame><IsLoop>True</IsLoop></EffekseerProject>")


def common(gen_infinite=True, gen_value=1, life=(100, 100, 100), gen_time=(1, 1, 1), bind=None, rot_bind=None):
    s = "<CommonValues><MaxGeneration>"
    s += "<Infinite>True</Infinite>" if gen_infinite else f"<Value>{gen_value}</Value>"
    s += "</MaxGeneration>"
    if bind is not None:
        s += f"<LocationEffectType>{bind}</LocationEffectType>"
    if rot_bind is not None:
        s += f"<RotationEffectType>{rot_bind}</RotationEffectType><ScaleEffectType>{rot_bind}</ScaleEffectType>"
    s += f"<Life>{rnd(*life)}</Life><Generation><GenerationTime>{rnd(*gen_time)}</GenerationTime></Generation></CommonValues>"
    return s


def spark_fountain():
    """~2 000 additive sparks alive at once: 20 spawned per frame, 90..110 frame life, gravity."""
    pva = ("<LocationValues><Type>1</Type><PVA>"
           f"<Location><X>{rnd(0, -0.05, 0.05)}</X><Z>{rnd(0, -0.05, 0.05)}</Z></Location>"
           f"<Velocity><X>{rnd(0, -0.03, 0.03)}</X><Y>{rnd(0.09, 0.06, 0.12)}</Y><Z>{rnd(0, -0.03, 0.03)}</Z></Velocity>"
           f"<Acceleration><Y>{rnd(-0.0027)}</Y></Acceleration></PVA></LocationValues>")
    scale = f"<ScalingValues><Type>3</Type><SinglePVA><Scale>{rnd(0.04, 0.03, 0.05)}</Scale></SinglePVA></ScalingValues>"
    rc = ("<RendererCommonValues><ColorTexture>tex/e4_soft_dot.png</ColorTexture><AlphaBlend>2</AlphaBlend>"
          "<EmissiveScaling>3</EmissiveScaling></RendererCommonValues>")
    draw = ("<DrawingValues><Type>2</Type>" + easing_color(color(255, 200, 120, 255), color(255, 70, 20, 0)) +
            "</DrawingValues>")
    sparks = node("Sparks", common(life=(100, 90, 110), gen_time=(0.05, 0.05, 0.05), bind=1) + pva + scale + rc + draw)
    return project(sparks, 240)


def ribbon_spiral():
    """Two cyan ribbons spiralling up from a spinning emitter (one ribbon point per frame, 40 frame life)."""
    spin = ("<RotationValues><Type>1</Type><PVA><Velocity>"
            f"<Y>{rnd(6)}</Y></Velocity></PVA></RotationValues>")
    arms = ""
    for side, x in (("L", 0.6), ("R", -0.6)):
        loc = ("<LocationValues><Type>1</Type><PVA>"
               f"<Location><X>{rnd(x)}</X></Location><Velocity><Y>{rnd(0.02)}</Y></Velocity></PVA></LocationValues>")
        rc = ("<RendererCommonValues><ColorTexture>tex/e4_strip.png</ColorTexture><AlphaBlend>2</AlphaBlend>"
              "<EmissiveScaling>2</EmissiveScaling></RendererCommonValues>")
        draw = ("<DrawingValues><Type>3</Type>" + easing_color(color(120, 220, 255, 255), color(40, 90, 255, 0)) +
                "<Ribbon><ViewpointDependent>True</ViewpointDependent><Position>1</Position><Position_Fixed_L>-0.07</Position_Fixed_L><Position_Fixed_R>0.07</Position_Fixed_R>"
                "<SplineDivision>2</SplineDivision></Ribbon></DrawingValues>")
        arms += node(f"Ribbon{side}", common(life=(40, 40, 40), bind=1, rot_bind=1) + loc + rc + draw)
    spinner = node("Spinner", common(gen_infinite=False, life=(100000, 100000, 100000)) + spin +
                   "<DrawingValues><Type>0</Type></DrawingValues>", arms)
    return project(spinner, 240)


def track_comet():
    """Three tilted orbiting comets drawn as tracks (width 0.04 / 0.18 / 0.01 front / middle / back)."""
    out = ""
    for i, (tilt, speed, radius, rgb) in enumerate(((20, 5, 1.0, (255, 150, 60)), (-35, -4, 1.3, (255, 90, 200)),
                                                     (70, 3.5, 0.8, (120, 255, 140)))):
        orbit = (f"<RotationValues><Type>0</Type><Fixed><Rotation><X>{tilt}</X></Rotation></Fixed></RotationValues>")
        spin = f"<RotationValues><Type>1</Type><PVA><Velocity><Y>{rnd(speed)}</Y></Velocity></PVA></RotationValues>"
        loc = f"<LocationValues><Type>0</Type><Fixed><Location><X>{radius}</X></Location></Fixed></LocationValues>"
        rc = ("<RendererCommonValues><ColorTexture>tex/e4_strip.png</ColorTexture><AlphaBlend>2</AlphaBlend>"
              "<EmissiveScaling>3</EmissiveScaling></RendererCommonValues>")
        edge = "<Type>0</Type><Fixed><A>0</A></Fixed>"
        mid = "<Type>0</Type><Fixed>" + "".join(f"<{k}>{v}</{k}>" for k, v in zip("RGBA", (*rgb, 255))) + "</Fixed>"
        draw = ("<DrawingValues><Type>6</Type>"
                f"<TrailColorLeft>{edge}</TrailColorLeft><TrailColorRight>{edge}</TrailColorRight>"
                f"<TrailColorLeftMiddle>{mid}</TrailColorLeftMiddle><TrailColorRightMiddle>{mid}</TrailColorRightMiddle>"
                f"<TrailColorCenter>{mid}</TrailColorCenter><TrailColorCenterMiddle>{mid}</TrailColorCenterMiddle>"
                "<Track><TrackSizeFor_Fixed>0.04</TrackSizeFor_Fixed><TrackSizeMiddle_Fixed>0.18</TrackSizeMiddle_Fixed>"
                "<TrackSizeBack_Fixed>0.01</TrackSizeBack_Fixed><SplineDivision>2</SplineDivision></Track></DrawingValues>")
        tail = node(f"Track{i}", common(life=(30, 30, 30), bind=1, rot_bind=1) + loc + rc + draw)
        spinner = node(f"Spin{i}", common(gen_infinite=False, life=(100000, 100000, 100000)) + spin +
                       "<DrawingValues><Type>0</Type></DrawingValues>", tail)
        out += node(f"Tilt{i}", common(gen_infinite=False, life=(100000, 100000, 100000)) + orbit +
                    "<DrawingValues><Type>0</Type></DrawingValues>", spinner)
    return project(out, 240)


EFFECTS = {"e4_spark_fountain": spark_fountain, "e4_ribbon_spiral": ribbon_spiral, "e4_track_comet": track_comet}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--editor", required=True, help="Effekseer 1.80.8 Tool/Effekseer.exe")
    args = ap.parse_args()
    os.makedirs(os.path.join(OUT, "tex"), exist_ok=True)
    soft_dot(os.path.join(OUT, "tex", "e4_soft_dot.png"))
    strip(os.path.join(OUT, "tex", "e4_strip.png"))
    for name, fn in EFFECTS.items():
        xml = os.path.join(OUT, f"{name}.efkproj.xml")
        with open(xml, "w", encoding="utf-8", newline="\n") as f:
            f.write('<?xml version="1.0" encoding="utf-8"?>\n' + fn() + "\n")
        efkefc = os.path.join(OUT, f"{name}.efkefc")
        efk = os.path.join(OUT, f"{name}.efk")
        r = subprocess.run([args.editor, "-cui", "-in", xml, "-o", efkefc, "-e", efk],
                           cwd=os.path.dirname(args.editor), capture_output=True, text=True, timeout=300)
        ok = os.path.isfile(efkefc) and os.path.isfile(efk)
        print(name, "ok" if ok else "FAILED", r.returncode, (r.stdout + r.stderr).strip()[-300:])
        if not ok:
            sys.exit(1)


if __name__ == "__main__":
    main()
