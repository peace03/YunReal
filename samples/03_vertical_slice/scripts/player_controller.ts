import type { ScriptContext, Transform } from "@yunreal/sdk";

export interface PlayerControllerProps {
    orbitRadiusX?: number;
    orbitRadiusZ?: number;
    angularSpeed?: number;
    hoverHeight?: number;
    bobAmplitude?: number;
    evadeFrequency?: number;
    arenaHalfExtent?: number;
}

interface DroneState {
    elapsedSec: number;
    anchorX: number;
    anchorZ: number;
    baseY: number;
}

const droneStates = new Map<number, DroneState>();

function finiteOr(value: unknown, fallback: number): number {
    return typeof value === "number" && Number.isFinite(value) ? value : fallback;
}

function clamp(value: number, minVal: number, maxVal: number): number {
    if (value < minVal) return minVal;
    if (value > maxVal) return maxVal;
    return value;
}

function readProps(
    ctx: ScriptContext<PlayerControllerProps>,
    props?: PlayerControllerProps
): Required<PlayerControllerProps> {
    const src = props ?? ctx.props ?? {};
    return {
        orbitRadiusX: finiteOr(src.orbitRadiusX, 2.0),
        orbitRadiusZ: finiteOr(src.orbitRadiusZ, 1.4),
        angularSpeed: finiteOr(src.angularSpeed, 0.85),
        hoverHeight: finiteOr(src.hoverHeight, 1.05),
        bobAmplitude: finiteOr(src.bobAmplitude, 0.14),
        evadeFrequency: finiteOr(src.evadeFrequency, 2.1),
        arenaHalfExtent: finiteOr(src.arenaHalfExtent, 6.0),
    };
}

function evaluateTrajectory(
    state: DroneState,
    cfg: Required<PlayerControllerProps>
): { x: number; y: number; z: number; yawDeg: number; rollDeg: number } {
    const theta = state.elapsedSec * cfg.angularSpeed;
    const rawX = state.anchorX + cfg.orbitRadiusX * Math.sin(theta);
    const rawZ =
        state.anchorZ +
        cfg.orbitRadiusZ * Math.cos(theta) +
        0.55 * Math.sin(theta * cfg.evadeFrequency);

    const limit = Math.max(0.5, cfg.arenaHalfExtent);
    const x = clamp(rawX, -limit, limit);
    const z = clamp(rawZ, -limit, limit);
    const y = cfg.hoverHeight + cfg.bobAmplitude * Math.sin(state.elapsedSec * 2.5);

    // Analytical velocity along the deterministic forward-and-evade curve.
    const vx = cfg.orbitRadiusX * cfg.angularSpeed * Math.cos(theta);
    const vz =
        -cfg.orbitRadiusZ * cfg.angularSpeed * Math.sin(theta) +
        0.55 * cfg.angularSpeed * cfg.evadeFrequency * Math.cos(theta * cfg.evadeFrequency);

    const yawDeg = (Math.atan2(vx, vz) * 180.0) / Math.PI;
    const rollDeg = clamp(-vx * 4.5, -22.0, 22.0);
    return { x, y, z, yawDeg, rollDeg };
}

export function onInit(
    ctx: ScriptContext<PlayerControllerProps>,
    props?: PlayerControllerProps
): void {
    const cfg = readProps(ctx, props);
    const tr: Transform = ctx.getTransform();
    const state: DroneState = {
        elapsedSec: 0.0,
        anchorX: 0.0,
        anchorZ: 0.0,
        baseY: tr.position[1],
    };
    droneStates.set(ctx.entityId, state);

    const pose = evaluateTrajectory(state, cfg);
    tr.position = [pose.x, pose.y, pose.z];
    tr.rotation_euler_deg = [0.0, pose.yawDeg, pose.rollDeg];
    ctx.setTransform(tr);
    ctx.log(`player_controller initialized for ${ctx.getName()}`);
}

export function onUpdate(
    ctx: ScriptContext<PlayerControllerProps>,
    dt: number,
    props?: PlayerControllerProps
): void {
    const safeDt = Number.isFinite(dt) && dt > 0.0 ? Math.min(dt, 0.25) : 0.0;
    const cfg = readProps(ctx, props);

    let state = droneStates.get(ctx.entityId);
    if (!state) {
        const cur = ctx.getTransform();
        state = {
            elapsedSec: 0.0,
            anchorX: 0.0,
            anchorZ: 0.0,
            baseY: cur.position[1],
        };
        droneStates.set(ctx.entityId, state);
    }

    // Player input: WASD / arrow keys slide the orbit centre around the arena.
    const steer = 3.5 * safeDt;
    if (ctx.isKeyDown("w") || ctx.isKeyDown("up")) state.anchorZ -= steer;
    if (ctx.isKeyDown("s") || ctx.isKeyDown("down")) state.anchorZ += steer;
    if (ctx.isKeyDown("a") || ctx.isKeyDown("left")) state.anchorX -= steer;
    if (ctx.isKeyDown("d") || ctx.isKeyDown("right")) state.anchorX += steer;
    const anchorLimit = Math.max(0.0, cfg.arenaHalfExtent - 1.0);
    state.anchorX = clamp(state.anchorX, -anchorLimit, anchorLimit);
    state.anchorZ = clamp(state.anchorZ, -anchorLimit, anchorLimit);

    state.elapsedSec += safeDt;
    const pose = evaluateTrajectory(state, cfg);

    const tr: Transform = ctx.getTransform();
    tr.position = [pose.x, pose.y, pose.z];
    tr.rotation_euler_deg = [0.0, pose.yawDeg, pose.rollDeg];
    ctx.setTransform(tr);
}

export function onHotReload(ctx: ScriptContext<PlayerControllerProps>): void {
    ctx.log(`player_controller hot-reloaded for ${ctx.getName()}`);
}

export function onDestroy(ctx: ScriptContext<PlayerControllerProps>): void {
    droneStates.delete(ctx.entityId);
}
