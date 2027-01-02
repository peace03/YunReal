"""Minimal shared helpers for YunReal Blender QA scripts (Blender 5.2+ LTS).

Adapted from EL4CTEO/blender-skills (MIT, commit b41afe28b202d88502666979493aaf093e3fccef).
Only the helpers used by the 10 scripts in tools/blender_qa/ are kept here.

Contract:
  run(**kwargs) -> dict                         # Python / Blender internal call
  blender -b f.blend -P <tool>.py -- --arg val  # CLI: prints one line "@@JSON@@{...}"
"""
import argparse
import contextlib
import json
import os
import sys

import bpy

MARK = "@@JSON@@"


def argv():
    """Arguments after '--' (Blender ignores them)."""
    return sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def _default(o):
    if isinstance(o, (set, frozenset)):
        return sorted(o)
    if hasattr(o, "__len__") and not isinstance(o, str):
        try:
            return [round(v, 5) if isinstance(v, float) else v for v in o]
        except TypeError:
            pass
    return str(o)


def emit(data):
    """Print compact JSON on one marked line."""
    print(MARK + json.dumps(data, separators=(",", ":"), default=_default, allow_nan=False), flush=True)
    return data


class SkillParser(argparse.ArgumentParser):
    def error(self, message):
        emit({"ok": False, "error": message, "usage": self.format_usage().strip()})
        self.exit(2)

    def describe(self):
        options = {}
        for action in self._actions:
            if action.dest == "help":
                continue
            entry = {}
            if action.dest != action.option_strings[0].lstrip("-").replace("-", "_"):
                entry["dest"] = action.dest
            if action.default is not None:
                entry["default"] = action.default
            if action.nargs == 0:
                entry["sets"] = action.const
            else:
                entry["type"] = getattr(action.type, "__name__", "str")
                if action.nargs is not None:
                    entry["nargs"] = action.nargs
            if action.required:
                entry["required"] = True
            if action.choices is not None:
                entry["choices"] = list(action.choices)
            if action.help:
                entry["help"] = action.help
            options[action.option_strings[0]] = entry
        return {"ok": True, "tool": self.prog, "description": self.description, "options": options}


def parser(doc):
    """Use the first paragraph of the module docstring as the tool description."""
    description = " ".join((doc or "").strip().split("\n\n")[0].split())
    return SkillParser(description=description, allow_abbrev=False)


def cli(run, p):
    """A completed check can return ok=true and pass=false. Only execution errors exit 1."""
    p.prog = os.path.basename(getattr(sys.modules["__main__"], "__file__", p.prog))
    flags = argv()
    if "--help" in flags or "-h" in flags:
        emit(p.describe())
        return
    args = p.parse_args(flags)
    try:
        kwargs = vars(args)
        save = kwargs.pop("save", None)
        if save and not save.lower().endswith(".blend"):
            raise ValueError("--save needs a .blend filename")
        result = run(**kwargs)
        if save and result.get("ok", True):
            path = os.path.abspath(bpy.path.abspath(save))
            os.makedirs(os.path.dirname(path), exist_ok=True)
            status = bpy.ops.wm.save_as_mainfile(filepath=path)
            if status != {"FINISHED"} or not os.path.isfile(path) or not os.path.getsize(path):
                raise RuntimeError(f"could not save {path}: {sorted(status)}")
            result["saved"] = path
        emit(result)
        if result.get("ok") is False and bpy.app.background:
            sys.exit(1)
    except Exception as e:
        emit({"ok": False, "error": f"{type(e).__name__}: {e}"})
        if bpy.app.background:
            sys.exit(1)


def add_common(p, save=True):
    """--objects / --save flags shared by most scripts."""
    p.add_argument("--objects", nargs="+", default=None,
                   help="exact object names (omit for the tool's default scope)")
    if save:
        p.add_argument("--save", default=None, help="CLI only: save .blend after a successful run")
    return p


def objects(names=None, types=("MESH",)):
    """Resolve names -> objects. No names: selected of `types`, else all visible of `types`."""
    if names is not None:
        if isinstance(names, str):
            names = [names]
        names = list(dict.fromkeys(names))
        if not names:
            raise ValueError("empty object list: pass names or omit objects for default scope")
        missing = [n for n in names if n not in bpy.data.objects]
        if missing:
            raise KeyError(f"objects not found: {missing}")
        return [bpy.data.objects[n] for n in names]
    bpy.context.view_layer.update()
    pool = [o for o in bpy.context.view_layer.objects if not types or o.type in types]
    sel = [o for o in pool if o.select_get()]
    return sel or [o for o in pool if o.visible_get()]


def resolve_object(name):
    """One object by name, with an actionable error instead of a bare KeyError."""
    try:
        return bpy.data.objects[name]
    except KeyError:
        raise KeyError(f"object not found: {name}") from None


def image_nodes(tree, _seen=None):
    """Image Texture nodes of a material tree, including those inside node groups."""
    seen = _seen if _seen is not None else set()
    if tree is None or tree in seen:
        return
    seen.add(tree)
    for n in tree.nodes:
        if n.type == "TEX_IMAGE":
            yield n
        elif n.type == "GROUP":
            yield from image_nodes(n.node_tree, seen)


def tag(block, tool):
    """Track outputs explicitly. A prefix alone does not establish ownership."""
    block["_bas_created_by"] = f"{tool}:{block.name}"
    return block


def owns(block, tool):
    """A renamed or duplicated block, or linked library data, is no longer ours to replace."""
    return (block is not None and not block.id_data.library
            and block.get("_bas_created_by") == f"{tool}:{block.name}")


def object_mode():
    """Leave edit/sculpt/pose modes; most data API work needs OBJECT mode."""
    ob = bpy.context.view_layer.objects.active
    if ob and ob.mode != "OBJECT":
        bpy.ops.object.mode_set(mode="OBJECT")


def select_only(objs, active=None):
    """Select exactly `objs` and make `active` (default first) active."""
    for o in bpy.context.view_layer.objects:
        o.select_set(False)
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = active or (objs[0] if objs else None)


@contextlib.contextmanager
def revealed(members):
    """Temporarily reveal `members` for edit/evaluation operators."""
    saved = []
    try:
        for m in members:
            try:
                hid = m.hide_get()
            except RuntimeError:
                hid = None
            saved.append((m, hid, m.hide_viewport, m.hide_select, m.hide_render))
            m.hide_viewport = m.hide_select = m.hide_render = False
            if hid:
                m.hide_set(False)
        yield
    finally:
        for m, hid, hv, hs, hr in saved:
            if hid:
                m.hide_set(True)
            m.hide_viewport, m.hide_select, m.hide_render = hv, hs, hr


@contextlib.contextmanager
def keep_selection():
    """Restore the active view layer's selection after temporary operator work in Object Mode."""
    layer = bpy.context.view_layer
    active = layer.objects.active
    selected = [o for o in layer.objects if o.select_get()]
    try:
        yield
    finally:
        select_only(selected, active)
        layer.objects.active = active


@contextlib.contextmanager
def evaluable(objs):
    """Let viewport-disabled objects evaluate. Otherwise Blender returns their raw mesh without modifiers."""
    disabled = [o for o in objs if o.hide_viewport]
    try:
        for o in disabled:
            o.hide_viewport = False
        bpy.context.view_layer.update()
        active = {o.original for o in bpy.context.evaluated_depsgraph_get().objects}
        raw = [o.name for o in objs if o not in active
               and (o.modifiers or getattr(o.data, "shape_keys", None))]
        if raw:
            raise ValueError(f"modifiers cannot be evaluated on {raw}: enable their collection in the active view layer")
        yield
    finally:
        for o in disabled:
            o.hide_viewport = True


@contextlib.contextmanager
def editable_faces(objs):
    """Select meshes for Edit Mode operators, which silently skip hidden objects and hidden faces."""
    object_mode()
    layer = bpy.context.view_layer
    with keep_selection(), revealed(objs):
        missing = [o.name for o in objs if layer.objects.get(o.name) != o or not o.visible_get()]
        if missing:
            raise ValueError(f"cannot edit {missing}: enable their collection in the active view layer")
        select_only(objs)
        hidden = []
        for me in {o.data for o in objs}:
            for part in (me.vertices, me.edges, me.polygons):
                flags = [False] * len(part)
                part.foreach_get("hide", flags)
                if any(flags):
                    hidden.append((me, part, flags))
                    part.foreach_set("hide", [False] * len(part))
        try:
            yield
        finally:
            object_mode()
            for me, part, flags in hidden:
                part.foreach_set("hide", flags)
                me.update()


def mesh_tris(ob, evaluated=True):
    """Triangle count (evaluated = with modifiers)."""
    if evaluated:
        eo = ob.evaluated_get(bpy.context.evaluated_depsgraph_get())
        me = eo.to_mesh()
        try:
            me.calc_loop_triangles()
            return len(me.loop_triangles)
        finally:
            eo.to_mesh_clear()
    me = ob.data
    me.calc_loop_triangles()
    return len(me.loop_triangles)


def r(v, n=4):
    """Round a float or a vector for compact JSON."""
    if isinstance(v, float):
        return round(v, n)
    return [round(x, n) for x in v]
