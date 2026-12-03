import type {
    Camera,
    DirectionalLight,
    Entity,
    InputActionDef,
    InputContextName,
    InputDeviceKind,
    MeshRenderer,
    Name,
    OnDestroyHook,
    OnFixedUpdateHook,
    OnHotReloadHook,
    OnInitHook,
    OnUpdateHook,
    PointLight,
    PostProcessVolume,
    ScriptComponent,
    ScriptContext,
    ScriptHooks,
    ScriptInput,
    ScriptSave,
    ScriptSettings,
    SkyAtmosphere,
    Transform,
    Vec3,
} from "@yunreal/sdk";

export type {
    Camera,
    DirectionalLight,
    Entity,
    InputActionDef,
    InputContextName,
    InputDeviceKind,
    MeshRenderer,
    Name,
    OnDestroyHook,
    OnFixedUpdateHook,
    OnHotReloadHook,
    OnInitHook,
    OnUpdateHook,
    PointLight,
    PostProcessVolume,
    ScriptComponent,
    ScriptContext,
    ScriptHooks,
    ScriptInput,
    ScriptSave,
    ScriptSettings,
    SkyAtmosphere,
    Transform,
    Vec3,
};

export * from "./camera";

export function vec3(x = 0, y = 0, z = 0): Vec3 {
    return [x, y, z];
}

export function addVec3(a: Vec3, b: Vec3): Vec3 {
    return [a[0] + b[0], a[1] + b[1], a[2] + b[2]];
}

export function scaleVec3(v: Vec3, scalar: number): Vec3 {
    return [v[0] * scalar, v[1] * scalar, v[2] * scalar];
}

export const Log = {
    info(message: string): void {
        if (typeof __yr_log === "function") {
            __yr_log(message);
        }
    },
    warn(message: string): void {
        if (typeof __yr_log === "function") {
            __yr_log("[warn] " + message);
        }
    },
    error(message: string): void {
        if (typeof __yr_log === "function") {
            __yr_log("[error] " + message);
        }
    },
};
