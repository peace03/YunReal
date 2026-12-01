import type { ScriptContext } from "@yunreal/sdk";

export interface GameRulesProps {
    targetOrbs?: number;
    matchDurationSec?: number;
    checkpointIntervalSec?: number;
}

export type ArenaPhase = "ready" | "active" | "completed";

export interface ArenaMatchState {
    phase: ArenaPhase;
    elapsedSec: number;
    fixedSteps: number;
    nextCheckpointSec: number;
    checkpointsReached: number;
    targetOrbs: number;
    matchDurationSec: number;
}

const matchStates = new Map<number, ArenaMatchState>();

function finiteOr(value: unknown, fallback: number): number {
    return typeof value === "number" && Number.isFinite(value) ? value : fallback;
}

function readProps(
    ctx: ScriptContext<GameRulesProps>,
    props?: GameRulesProps
): Required<GameRulesProps> {
    const src = props ?? ctx.props ?? {};
    return {
        targetOrbs: Math.max(1, Math.floor(finiteOr(src.targetOrbs, 3))),
        matchDurationSec: Math.max(1.0, finiteOr(src.matchDurationSec, 60.0)),
        checkpointIntervalSec: Math.max(0.5, finiteOr(src.checkpointIntervalSec, 5.0)),
    };
}

export function getArenaMatchState(entityId: number): ArenaMatchState | undefined {
    return matchStates.get(entityId);
}

export function onInit(
    ctx: ScriptContext<GameRulesProps>,
    props?: GameRulesProps
): void {
    const cfg = readProps(ctx, props);
    const state: ArenaMatchState = {
        phase: "active",
        elapsedSec: 0.0,
        fixedSteps: 0,
        nextCheckpointSec: cfg.checkpointIntervalSec,
        checkpointsReached: 0,
        targetOrbs: cfg.targetOrbs,
        matchDurationSec: cfg.matchDurationSec,
    };
    matchStates.set(ctx.entityId, state);
    ctx.log(
        `arena_rules active: targetOrbs=${state.targetOrbs}, duration=${state.matchDurationSec}s`
    );
}

export function onFixedUpdate(
    ctx: ScriptContext<GameRulesProps>,
    fixedDt: number,
    props?: GameRulesProps
): void {
    const state = matchStates.get(ctx.entityId);
    if (!state || state.phase !== "active") {
        return;
    }
    const safeDt = Number.isFinite(fixedDt) && fixedDt > 0.0 ? fixedDt : 0.0;
    if (safeDt > 0.0) {
        state.fixedSteps += 1;
    }
    const cfg = readProps(ctx, props);
    state.targetOrbs = cfg.targetOrbs;
    state.matchDurationSec = cfg.matchDurationSec;
}

export function onUpdate(
    ctx: ScriptContext<GameRulesProps>,
    dt: number,
    props?: GameRulesProps
): void {
    const cfg = readProps(ctx, props);
    let state = matchStates.get(ctx.entityId);
    if (!state) {
        onInit(ctx, props);
        state = matchStates.get(ctx.entityId);
        if (!state) {
            return;
        }
    }
    if (state.phase !== "active") {
        return;
    }

    const safeDt = Number.isFinite(dt) && dt > 0.0 ? Math.min(dt, 0.25) : 0.0;
    state.elapsedSec += safeDt;

    while (state.elapsedSec >= state.nextCheckpointSec) {
        state.checkpointsReached += 1;
        ctx.log(
            `arena_rules checkpoint #${state.checkpointsReached} at t=${state.elapsedSec.toFixed(2)}s`
        );
        state.nextCheckpointSec += cfg.checkpointIntervalSec;
    }

    if (state.elapsedSec >= state.matchDurationSec) {
        state.phase = "completed";
        ctx.log(
            `arena_rules completed after ${state.elapsedSec.toFixed(2)}s (${state.fixedSteps} fixed steps)`
        );
    }
}

export function onHotReload(ctx: ScriptContext<GameRulesProps>): void {
    ctx.log(`arena_rules hot-reloaded for ${ctx.getName()}`);
}

export function onDestroy(ctx: ScriptContext<GameRulesProps>): void {
    matchStates.delete(ctx.entityId);
}
