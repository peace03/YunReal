import type { ScriptContext, Transform } from "@yunreal/sdk";

export interface OrbSpinnerProps {
    spinSpeedDeg?: number;
    bobAmplitude?: number;
    bobFrequency?: number;
    phaseOffset?: number;
    collectRadius?: number;
}

/** Collected orbs are parked here (below the floor); game_rules counts them by this. */
export const COLLECTED_Y = -50.0;

interface OrbState {
    collected: boolean;
    elapsedSec: number;
    baseY: number;
    yawDeg: number;
}

const orbStates = new Map<number, OrbState>();

function finiteOr(value: unknown, fallback: number): number {
    return typeof value === "number" && Number.isFinite(value) ? value : fallback;
}

function readProps(
    ctx: ScriptContext<OrbSpinnerProps>,
    props?: OrbSpinnerProps
): Required<OrbSpinnerProps> {
    const src = props ?? ctx.props ?? {};
    return {
        spinSpeedDeg: finiteOr(src.spinSpeedDeg, 90.0),
        bobAmplitude: finiteOr(src.bobAmplitude, 0.25),
        bobFrequency: finiteOr(src.bobFrequency, 2.2),
        phaseOffset: finiteOr(src.phaseOffset, 0.0),
        collectRadius: finiteOr(src.collectRadius, 0.6),
    };
}

export function onInit(
    ctx: ScriptContext<OrbSpinnerProps>,
    props?: OrbSpinnerProps
): void {
    const cfg = readProps(ctx, props);
    const tr: Transform = ctx.getTransform();
    const state: OrbState = {
        collected: false,
        elapsedSec: 0.0,
        baseY: tr.position[1],
        yawDeg: tr.rotation_euler_deg[1],
    };
    orbStates.set(ctx.entityId, state);

    tr.position[1] = state.baseY + cfg.bobAmplitude * Math.sin(cfg.phaseOffset);
    ctx.setTransform(tr);
}

export function onUpdate(
    ctx: ScriptContext<OrbSpinnerProps>,
    dt: number,
    props?: OrbSpinnerProps
): void {
    const safeDt = Number.isFinite(dt) && dt > 0.0 ? Math.min(dt, 0.25) : 0.0;
    const cfg = readProps(ctx, props);

    let state = orbStates.get(ctx.entityId);
    if (!state) {
        const cur = ctx.getTransform();
        state = {
            collected: false,
            elapsedSec: 0.0,
            baseY: cur.position[1],
            yawDeg: cur.rotation_euler_deg[1],
        };
        orbStates.set(ctx.entityId, state);
    }

    if (state.collected) {
        return;
    }
    const drone = ctx.findTransform("hero_drone");
    const self = ctx.getTransform();
    if (drone) {
        const dx = drone.position[0] - self.position[0];
        const dy = drone.position[1] - self.position[1];
        const dz = drone.position[2] - self.position[2];
        if (dx * dx + dy * dy + dz * dz < cfg.collectRadius * cfg.collectRadius) {
            state.collected = true;
            self.position[1] = COLLECTED_Y;
            ctx.setTransform(self);
            ctx.log(`${ctx.getName()} collected`);
            return;
        }
    }

    state.elapsedSec += safeDt;
    state.yawDeg = (state.yawDeg + cfg.spinSpeedDeg * safeDt) % 360.0;

    const phase = state.elapsedSec * cfg.bobFrequency + cfg.phaseOffset;
    const tr: Transform = ctx.getTransform();
    tr.position[1] = state.baseY + cfg.bobAmplitude * Math.sin(phase);
    tr.rotation_euler_deg = [
        8.0 * Math.sin(phase * 0.5),
        state.yawDeg,
        0.0,
    ];
    ctx.setTransform(tr);
}

export function onHotReload(ctx: ScriptContext<OrbSpinnerProps>): void {
    ctx.log(`orb_spinner hot-reloaded for ${ctx.getName()}`);
}

export function onDestroy(ctx: ScriptContext<OrbSpinnerProps>): void {
    orbStates.delete(ctx.entityId);
}
