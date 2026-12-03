// ECR-U03 camera game feel: frame-rate independent smoothing, a collision-aware spring arm,
// distance-driven head-bob (render-only via ctx.setCameraOffset), FOV kick and a Catmull-Rom
// camera track. Every effect has its own accessibility toggle (loadCameraFeelOptions).
import type { ScriptContext, Vec3 } from "@yunreal/sdk";

type AnyContext = ScriptContext<any>;

const DEG = Math.PI / 180;

function add(a: Vec3, b: Vec3): Vec3 {
    return [a[0] + b[0], a[1] + b[1], a[2] + b[2]];
}

function scale(v: Vec3, s: number): Vec3 {
    return [v[0] * s, v[1] * s, v[2] * s];
}

function cross(a: Vec3, b: Vec3): Vec3 {
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
}

function normalize(v: Vec3): Vec3 | undefined {
    const len = Math.hypot(v[0], v[1], v[2]);
    return len > 1e-6 && Number.isFinite(len) ? scale(v, 1 / len) : undefined;
}

/** Frame-rate independent smoothing: closes half of the gap to `target` every `halfLife`
 *  seconds, so 30/60/144 Hz reach the same value after the same time. dt <= 0 keeps `current`;
 *  halfLife <= 0 snaps. */
export function damp(current: number, target: number, halfLife: number, dt: number): number {
    if (!(dt > 0)) return current;
    if (!(halfLife > 0)) return target;
    return target + (current - target) * Math.pow(2, -dt / halfLife);
}

export function dampVec3(current: Vec3, target: Vec3, halfLife: number, dt: number): Vec3 {
    return [
        damp(current[0], target[0], halfLife, dt),
        damp(current[1], target[1], halfLife, dt),
        damp(current[2], target[2], halfLife, dt),
    ];
}

/** Shortest signed difference b - a in degrees, in [-180, 180). */
export function deltaAngleDeg(a: number, b: number): number {
    return ((((b - a) % 360) + 540) % 360) - 180;
}

/** Player-facing toggles. Every effect can be switched off on its own (motion sickness). */
export interface CameraFeelOptions {
    /** false: the arm snaps to the collision distance without easing (still never clips). */
    springArm: boolean;
    headBob: boolean;
    /** Head-bob amplitude multiplier 0..1. */
    headBobStrength: number;
    fovKick: boolean;
    /** Handheld shake on camera tracks. */
    splineShake: boolean;
}

export const defaultCameraFeelOptions: Readonly<CameraFeelOptions> = {
    springArm: true,
    headBob: true,
    headBobStrength: 1,
    fovKick: true,
    splineShake: true,
};

/** Reads camera.spring_arm / camera.head_bob / camera.head_bob_strength / camera.fov_kick /
 *  camera.spline_shake from ctx.settings (defaults when missing or not connected). */
export function loadCameraFeelOptions(ctx: AnyContext): CameraFeelOptions {
    const d = defaultCameraFeelOptions;
    const strength = ctx.settings.get("camera.head_bob_strength", d.headBobStrength);
    return {
        springArm: ctx.settings.get("camera.spring_arm", d.springArm) === true,
        headBob: ctx.settings.get("camera.head_bob", d.headBob) === true,
        headBobStrength: Number.isFinite(strength) ? Math.min(Math.max(strength, 0), 1) : 1,
        fovKick: ctx.settings.get("camera.fov_kick", d.fovKick) === true,
        splineShake: ctx.settings.get("camera.spline_shake", d.splineShake) === true,
    };
}

export interface SpringArmOptions {
    /** Rest length in metres. */
    length: number;
    /** Half-size of the probe square around the centre ray (camera near-plane footprint). */
    probeRadius?: number;
    /** The arm never gets shorter than this. */
    minLength?: number;
    /** Collider layers that block the camera (default all). */
    layerMask?: number;
    /** Half-life of growing back after an obstacle is gone (shrinking is instant). */
    returnHalfLife?: number;
}

/** Third-person boom: five rays (centre + four corners of the probe square) from the pivot
 *  along `back`; the camera sits in front of the closest hit. */
export class SpringArm {
    length: number;
    probeRadius: number;
    minLength: number;
    layerMask: number | undefined;
    returnHalfLife: number;
    /** Current arm length after collision and easing. */
    current: number;

    constructor(opts: SpringArmOptions) {
        this.length = Math.max(opts.length, 0);
        this.probeRadius = Math.max(opts.probeRadius ?? 0.2, 0);
        this.minLength = Math.min(Math.max(opts.minLength ?? 0.2, 0), this.length);
        this.layerMask = opts.layerMask;
        this.returnHalfLife = opts.returnHalfLife ?? 0.15;
        this.current = this.length;
    }

    /** Collision-limited arm length for this frame (no easing). */
    probe(ctx: AnyContext, pivot: Vec3, back: Vec3): number {
        const dir = normalize(back);
        if (!dir) return this.length;
        const right = normalize(cross(dir, [0, 1, 0])) ?? [1, 0, 0];
        const up = cross(right, dir);
        const r = this.probeRadius;
        const offsets: Vec3[] = [
            [0, 0, 0],
            add(scale(right, r), scale(up, r)),
            add(scale(right, -r), scale(up, r)),
            add(scale(right, r), scale(up, -r)),
            add(scale(right, -r), scale(up, -r)),
        ];
        let best = this.length;
        for (const o of offsets) {
            const hit = ctx.raycast(add(pivot, o), dir, this.length + r, this.layerMask);
            if (hit.hit && hit.distance !== undefined) {
                best = Math.min(best, hit.distance - r);
            }
        }
        return Math.max(best, this.minLength);
    }

    /** Camera position for this frame. Obstacles shorten the arm at once; it grows back with
     *  `returnHalfLife` (instantly when `smooth` is false). */
    update(ctx: AnyContext, pivot: Vec3, back: Vec3, dt: number, smooth = true): Vec3 {
        const target = this.probe(ctx, pivot, back);
        this.current =
            target < this.current || !smooth ? target : damp(this.current, target, this.returnHalfLife, dt);
        const dir = normalize(back) ?? [0, 0, 1];
        return add(pivot, scale(dir, this.current));
    }
}

export interface HeadBobOptions {
    /** Metres walked per full left-right cycle (two vertical bobs). */
    stepLength?: number;
    /** Vertical amplitude in metres. */
    amplitude?: number;
    /** Lateral sway in metres. */
    sway?: number;
    /** Roll in degrees. */
    rollDeg?: number;
    /** Fade in/out half-life when starting/stopping. */
    halfLife?: number;
}

/** Walk bob driven by the distance travelled, so its rhythm matches the steps at any frame
 *  rate. Applied with ctx.setCameraOffset: physics and aiming never see it. */
export class HeadBob {
    stepLength: number;
    amplitude: number;
    sway: number;
    rollDeg: number;
    halfLife: number;
    phase = 0;
    weight = 0;

    constructor(opts: HeadBobOptions = {}) {
        this.stepLength = Math.max(opts.stepLength ?? 1.4, 0.05);
        this.amplitude = opts.amplitude ?? 0.035;
        this.sway = opts.sway ?? 0.02;
        this.rollDeg = opts.rollDeg ?? 0.5;
        this.halfLife = opts.halfLife ?? 0.08;
    }

    /** `speed`: horizontal ground speed in m/s (0 while airborne). Returns the applied offset. */
    update(
        ctx: AnyContext,
        speed: number,
        dt: number,
        options: Pick<CameraFeelOptions, "headBob" | "headBobStrength"> = defaultCameraFeelOptions
    ): { position: Vec3; rotationDeg: Vec3 } {
        const moving = Number.isFinite(speed) && speed > 0.1;
        if (dt > 0 && moving) {
            this.phase = (this.phase + ((speed * dt) / this.stepLength) * 2 * Math.PI) % (2 * Math.PI);
        }
        this.weight = damp(this.weight, moving ? 1 : 0, this.halfLife, dt);
        const w = options.headBob ? this.weight * options.headBobStrength : 0;
        const offset = {
            position: [
                this.sway * Math.sin(this.phase) * w,
                this.amplitude * Math.sin(2 * this.phase) * w,
                0,
            ] as Vec3,
            rotationDeg: [0, 0, this.rollDeg * Math.sin(this.phase) * w] as Vec3,
        };
        ctx.setCameraOffset(offset);
        return offset;
    }
}

/** FOV kick: short impulses (landing, hit) plus a sustained offset (sprint), both eased. */
export class FovKick {
    baseFovDeg: number;
    maxKickDeg: number;
    halfLife: number;
    sustained = 0;
    current = 0;
    impulse = 0;

    constructor(baseFovDeg: number, opts: { maxKickDeg?: number; halfLife?: number } = {}) {
        // Non-finite inputs fall back to defaults so NaN/Inf never reach ctx.setCameraFov.
        this.baseFovDeg = Number.isFinite(baseFovDeg) ? baseFovDeg : 60;
        const maxKick = Math.abs(opts.maxKickDeg ?? 12);
        this.maxKickDeg = Number.isFinite(maxKick) ? maxKick : 12;
        this.halfLife = Number.isFinite(opts.halfLife) ? opts.halfLife! : 0.12;
    }

    kick(deg: number): void {
        if (Number.isFinite(deg)) this.impulse += deg;
    }

    setSustained(deg: number): void {
        this.sustained = Number.isFinite(deg) ? deg : 0;
    }

    /** Applies and returns the field of view (base only when `enabled` is false). */
    update(ctx: AnyContext, dt: number, enabled = true): number {
        this.current = damp(this.current, this.sustained, this.halfLife, dt);
        this.impulse = damp(this.impulse, 0, this.halfLife, dt);
        const kick = Math.min(Math.max(this.current + this.impulse, -this.maxKickDeg), this.maxKickDeg);
        let fov = this.baseFovDeg + (enabled ? kick : 0);
        if (!Number.isFinite(fov)) {
            // A field set to NaN/Inf from outside: drop the kick state instead of propagating it.
            this.current = 0;
            this.impulse = 0;
            fov = Number.isFinite(this.baseFovDeg) ? this.baseFovDeg : 60;
        }
        ctx.setCameraFov(fov);
        return fov;
    }
}

export interface CameraKey {
    /** Seconds from the start of the track. */
    t: number;
    position: Vec3;
    rotationDeg: Vec3;
    fovDeg?: number;
}

export interface CameraSample {
    position: Vec3;
    rotationDeg: Vec3;
    fovDeg?: number;
}

function finiteVec(v: Vec3): boolean {
    return Array.isArray(v) && v.length === 3 && v.every(Number.isFinite);
}

function catmullRom(p0: number, p1: number, p2: number, p3: number, u: number): number {
    const u2 = u * u;
    return 0.5 * (2 * p1 + (p2 - p0) * u + (2 * p0 - 5 * p1 + 4 * p2 - p3) * u2 + (3 * p1 - p0 - 3 * p2 + p3) * u2 * u);
}

/** Smoothstep easing for camera tracks. */
export function easeInOut(u: number): number {
    return u * u * (3 - 2 * u);
}

/** Catmull-Rom camera rail through keys (sorted by t; a later key with the same t replaces the
 *  earlier one; keys with non-finite t/position/rotation are dropped, a non-finite fovDeg is
 *  ignored). Rotations take the shortest way. */
export class CameraTrack {
    readonly keys: CameraKey[];
    loop: boolean;
    ease: (u: number) => number;
    /** Handheld shake amplitude in degrees (0 = off). */
    shakeDeg: number;

    constructor(keys: CameraKey[], opts: { loop?: boolean; ease?: (u: number) => number; shakeDeg?: number } = {}) {
        const valid = keys
            .filter((k) => Number.isFinite(k.t) && finiteVec(k.position) && finiteVec(k.rotationDeg))
            .map((k, i) => ({ k, i }))
            .sort((a, b) => a.k.t - b.k.t || a.i - b.i)
            .map((e) => ({ ...e.k, fovDeg: Number.isFinite(e.k.fovDeg) ? e.k.fovDeg : undefined }));
        this.keys = valid.filter((k, i) => i + 1 >= valid.length || valid[i + 1].t !== k.t);
        this.loop = opts.loop ?? false;
        this.ease = opts.ease ?? ((u) => u);
        this.shakeDeg = Number.isFinite(opts.shakeDeg) ? opts.shakeDeg! : 0;
    }

    get duration(): number {
        return this.keys.length < 2 ? 0 : this.keys[this.keys.length - 1].t - this.keys[0].t;
    }

    /** Pose at `time` seconds (clamped, or wrapped when looping); undefined without keys. */
    sample(time: number, shake = true): CameraSample | undefined {
        const keys = this.keys;
        if (keys.length === 0) return undefined;
        const first = keys[0];
        if (keys.length === 1 || !Number.isFinite(time)) {
            return { position: [...first.position], rotationDeg: [...first.rotationDeg], fovDeg: first.fovDeg };
        }
        let t = time - first.t;
        const dur = this.duration;
        t = this.loop ? ((t % dur) + dur) % dur : Math.min(Math.max(t, 0), dur);
        t += first.t;
        let i = 0;
        while (i < keys.length - 2 && t >= keys[i + 1].t) i++;
        const k1 = keys[i];
        const k2 = keys[i + 1];
        const linear = Math.min(Math.max((t - k1.t) / (k2.t - k1.t), 0), 1);
        const eased = this.ease(linear);
        const u = Number.isFinite(eased) ? eased : linear;
        const k0 = keys[i - 1];
        const k3 = keys[i + 2];

        const position = [0, 1, 2].map((c) => {
            const p1 = k1.position[c];
            const p2 = k2.position[c];
            const p0 = k0 ? k0.position[c] : 2 * p1 - p2;
            const p3 = k3 ? k3.position[c] : 2 * p2 - p1;
            return catmullRom(p0, p1, p2, p3, u);
        }) as Vec3;
        const rotationDeg = [0, 1, 2].map((c) => {
            const r1 = k1.rotationDeg[c];
            const r2 = r1 + deltaAngleDeg(r1, k2.rotationDeg[c]);
            const r0 = k0 ? r1 - deltaAngleDeg(k0.rotationDeg[c], r1) : 2 * r1 - r2;
            const r3 = k3 ? r2 + deltaAngleDeg(k2.rotationDeg[c], k3.rotationDeg[c]) : 2 * r2 - r1;
            return catmullRom(r0, r1, r2, r3, u);
        }) as Vec3;
        if (shake && this.shakeDeg > 0) {
            // Smooth low-frequency handheld noise (sum of incommensurate sines).
            rotationDeg[0] += this.shakeDeg * (Math.sin(t * 1.7) * 0.6 + Math.sin(t * 3.1) * 0.4);
            rotationDeg[1] += this.shakeDeg * (Math.sin(t * 1.3 + 1) * 0.6 + Math.sin(t * 2.9) * 0.4);
        }
        const fovDeg =
            k1.fovDeg !== undefined && k2.fovDeg !== undefined ? k1.fovDeg + (k2.fovDeg - k1.fovDeg) * u : k1.fovDeg;
        return { position, rotationDeg, fovDeg };
    }

    /** Moves this script's camera to the pose at `time` (scale kept). False without keys. */
    apply(
        ctx: AnyContext,
        time: number,
        options: Pick<CameraFeelOptions, "splineShake"> = defaultCameraFeelOptions
    ): boolean {
        const pose = this.sample(time, options.splineShake);
        if (!pose) return false;
        const tr = ctx.getTransform();
        ctx.setTransform({ position: pose.position, rotation_euler_deg: pose.rotationDeg, scale: tr.scale });
        if (pose.fovDeg !== undefined && Number.isFinite(pose.fovDeg)) ctx.setCameraFov(pose.fovDeg);
        return true;
    }
}

/** Unit forward (-Z) of a yaw/pitch camera in degrees (YXZ order, like Transform). */
export function forwardFromYawPitch(yawDeg: number, pitchDeg: number): Vec3 {
    const y = yawDeg * DEG;
    const p = pitchDeg * DEG;
    return [-Math.sin(y) * Math.cos(p), Math.sin(p), -Math.cos(y) * Math.cos(p)];
}
