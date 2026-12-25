import type { ScriptContext } from "@yunreal/sdk";

// Item 194 (Phase C1) first-person walker for the Upsilon greybox: WASD / arrows move, mouse looks
// (locked), Shift runs. Hold the left mouse button on a door, drawer, valve, cable plug or prop to
// grab it (the engine's Interactor does the physics; while a door / drawer / valve is dragged the
// player host sends this script no mouse motion, so the view stays still). Right click throws.
// props.autoWalkSec > 0: walk forward that long without input (headless route playtest).
const s = { yaw: 0, pitch: 0, t: 0 };

export function onInit(ctx: ScriptContext): void {
    const tr = ctx.getTransform();
    s.yaw = tr.rotation_euler_deg[1];
    s.pitch = tr.rotation_euler_deg[0];
    ctx.setMouseLocked(true);
}

export function onUpdate(ctx: ScriptContext, dt: number): void {
    const m = ctx.getMouse();
    s.yaw -= m.dx * 0.12;
    s.pitch = Math.max(-80, Math.min(80, s.pitch - m.dy * 0.12));
    if (ctx.isKeyDown("q")) s.yaw += 90 * dt;
    if (ctx.isKeyDown("e")) s.yaw -= 90 * dt;
    // r / f: keyboard pitch, for replayed input (QA, playtests) that has no mouse.
    if (ctx.isKeyDown("r")) s.pitch = Math.min(80, s.pitch + 60 * dt);
    if (ctx.isKeyDown("f")) s.pitch = Math.max(-80, s.pitch - 60 * dt);

    let fwd = 0;
    let right = 0;
    if (ctx.isKeyDown("w") || ctx.isKeyDown("up")) fwd += 1;
    if (ctx.isKeyDown("s") || ctx.isKeyDown("down")) fwd -= 1;
    if (ctx.isKeyDown("d") || ctx.isKeyDown("right")) right += 1;
    if (ctx.isKeyDown("a") || ctx.isKeyDown("left")) right -= 1;
    s.t += dt;
    const auto = Number((ctx.props as Record<string, unknown>).autoWalkSec ?? 0);
    if (auto > 0 && s.t < auto) fwd = 1;
    const len = Math.hypot(fwd, right);
    const speed = ctx.isKeyDown("shift") ? 4.0 : 1.8;
    const y = (s.yaw * Math.PI) / 180;
    const fx = -Math.sin(y);
    const fz = -Math.cos(y);
    const rx = Math.cos(y);
    const rz = -Math.sin(y);
    let vx = 0;
    let vz = 0;
    if (len > 0) {
        vx = ((fx * fwd + rx * right) / len) * speed;
        vz = ((fz * fwd + rz * right) / len) * speed;
    }
    ctx.moveCharacter([vx, 0, vz]);

    const tr = ctx.getTransform();
    tr.rotation_euler_deg = [s.pitch, s.yaw, 0];
    ctx.setTransform(tr);
}
