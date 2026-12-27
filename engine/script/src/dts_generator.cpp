#include "script_internal.hpp"

#include <exception>
#include <fstream>
#include <system_error>

namespace yr::script::detail {

namespace {

// Two adjacent raw literals: MSVC caps a single string literal piece at ~16 KB (C2026).
constexpr std::string_view kYunRealSdkDts =
R"dts(// Auto-generated YunReal Engine TypeScript SDK definitions (Phase 2).
// Keep synchronized with engine/ecs/include/yunreal/ecs/components.hpp.

export type Vec3 = [number, number, number];

export interface Transform {
    position: Vec3;
    rotation_euler_deg: Vec3;
    scale: Vec3;
}

export interface Name {
    value: string;
}

export interface Camera {
    fov_deg: number;
    near_plane: number;
    far_plane: number;
    primary: boolean;
    /** orthographic = parallel rays along the Transform; isometric = rig around iso_target / iso_focus */
    projection?: "perspective" | "orthographic" | "isometric";
    /** metres from the bottom to the top of the image */
    ortho_height_m?: number;
    iso_yaw_deg?: number;
    /** 35.264 = true isometric, 30 = 2:1 pixel-art tiles */
    iso_pitch_deg?: number;
    /** 0 = automatic */
    iso_distance_m?: number;
    /** entity to follow, "" = the world origin */
    iso_target?: string;
    /** offset from the target (m) */
    iso_focus?: Vec3;
}

export interface MeshRenderer {
    mesh: string;
    material: string;
    cast_shadows: boolean;
    visible: boolean;
    lod_enabled?: boolean;
    lod1_distance?: number;
    lod2_distance?: number;
    /** Per glTF part .yun.mat.json overrides (part = glTF material / mesh name or "#<n>"), after material. */
    part_materials?: { part: string; material: string }[];
}

export interface DirectionalLight {
    color: Vec3;
    intensity_lux: number;
    cast_shadows: boolean;
    shadow_max_distance?: number;
    shadow_resolution?: number;
}

export interface PointLight {
    color: Vec3;
    intensity_lumens: number;
    radius: number;
    source_radius?: number;
    flicker?: number;
}

export interface ScriptComponent {
    module_path: string;
    props_json: string;
    enabled: boolean;
}

export interface SkyAtmosphere {
    sun_intensity: number;
    rayleigh_scattering: Vec3;
    mie_scattering: number;
    mie_anisotropy: number;
    planet_radius_km: number;
    atmosphere_height_km: number;
    ozone_density: number;
    dynamic_sky?: boolean;
    cloud_enabled?: boolean;
    cloud_coverage?: number;
    cloud_type?: number;
    cloud_density?: number;
    cloud_base_m?: number;
    cloud_thickness_m?: number;
    cloud_wind?: [number, number];
    cloud_shadow_strength?: number;
    moon_intensity?: number;
    sky_intensity?: number;
    sky_tint?: Vec3;
    ibl_intensity?: number;
    time_of_day_h?: number;
    latitude_deg?: number;
    day_of_year?: number;
    north_heading_deg?: number;
}

export interface PostProcessVolume {
    bloom_enabled: boolean;
    bloom_intensity: number;
    bloom_threshold: number;
    taa_enabled: boolean;
    exposure_ev: number;
    volumetric_fog_enabled: boolean;
    fog_density: number;
    fog_anisotropy: number;
    gtao_radius: number;
    gtao_intensity: number;
    fog_max_distance?: number;
    fog_height_falloff?: number;
    fog_base_height?: number;
    aerial_perspective_strength?: number;
    tonemap_contrast?: number;
    tonemap_saturation?: number;
    /** 0 = Default, 1 = Punchy. */
    tonemap_look?: number;
    /** Histogram eye adaptation (exposure_ev stays a compensation offset). Default off. */
    auto_exposure_enabled?: boolean;
    min_ev?: number;
    max_ev?: number;
    /** 1/s toward a brighter / darker scene. */
    adaptation_speed_up?: number;
    adaptation_speed_down?: number;
    /** Histogram fraction ignored at the dark / bright end (0..1, low < high). */
    histogram_low_percentile?: number;
    histogram_high_percentile?: number;
    /** Bokeh depth of field (physical camera). Default off. */
    dof_enabled?: boolean;
    focus_distance_m?: number;
    aperture_f_stop?: number;
    sensor_height_mm?: number;
    /** Camera + object motion blur; 0 shutter = off. Default off. */
    motion_blur_enabled?: boolean;
    shutter_angle_deg?: number;
    /** Sun ghosts/halo scaled by sun visibility (0 = off). */
    lens_flare_intensity?: number;
    vignette_intensity?: number;
    chromatic_aberration?: number;
    /** Linear RGB gains before tone mapping. */
    white_balance?: Vec3;
    /** Scene-relative 1024x32 PNG strip (32 slices of 32x32, blue = slice); "" = none. */
    lut_texture?: string;
    lut_intensity?: number;
    /** ECR-G09 sun contact shadows (screen-space march up to the max length, meters). Default on, 0.5. */
    contact_shadows_enabled?: boolean;
    contact_shadow_max_length_m?: number;
    /** AO-driven occlusion of the direct sun light (0 = off .. 1). Default 0. */
    micro_shadow_intensity?: number;
    /** Screen-space occlusion of the sky reflection on opaque surfaces by on-screen geometry (0 = off .. 1). Default 0. */
    ssr_sky_occlusion?: number;
    /** Sky-lit fog: > 0 lights the froxel fog and LocalFogVolumes with this scale of the dynamic sky (Sky-SH) instead of the fixed ambient. Default 0. */
    fog_sky_ambient?: number;
    /** Cubic B-spline froxel reconstruction in the fog composite (no froxel blocks on noisy fog volumes). Default false. */
    fog_smooth_froxels?: boolean;
    /** Leaf transmission: pigment-tinted back light and sky light through the back face of translucent leaves (0 = previous term .. 1). Default 0. */
    foliage_transmission?: number;
    /** GTAO distance fade: AO fades out where gtao_radius projects below this many pixels (0 = off). Default 0. */
    gtao_min_radius_px?: number;
    probe_gi_enabled?: boolean;
    probe_gi_spacing_m?: number;
    probe_gi_intensity?: number;
    probe_gi_rays?: number;
    probe_gi_method?: number;
    probe_gi_ground_bounce?: number;
    probe_gi_tint?: Vec3;
    probe_gi_ibl_mix?: number;
    many_lights_enabled?: boolean;
    many_lights_candidates?: number;
    many_lights_reuse?: boolean;
    surface_detail?: number;
    rock_detail?: number;
    rock_detail_scale?: number;
    rock_detail_fade_distance_m?: number;
    rock_detail_patchiness?: number;
    film_grain?: number;
    /** Item 195 gaze debug view: 0 off, 1 L* value check, 2 saturation heat map, 3 five value zones. */
    debug_view?: number;
    /** Phase H-b lens droplets (rain / camera.splash on the camera lens). Default off. */
    lens_droplets_enabled?: boolean;
    lens_droplets_amount?: number;
    lens_droplets_size?: number;
    lens_droplets_refraction?: number;
    lens_droplets_blur?: number;
    lens_droplets_highlight?: number;
    lens_droplets_trickle?: number;
    lens_droplets_evaporation_s?: number;
}

/** ECR-G09 World Partition: cells_dir/cell_<x>_<z>.yun.cell.json streamed around the camera. */
export interface WorldPartition {
    cells_dir: string;
    cell_size_m?: number;
    load_radius_m?: number;
    unload_radius_m?: number;
    hlod_radius_m?: number;
    commit_budget_ms?: number;
    destroy_delay_frames?: number;
}

/** ECR-G09 deferred decal: the entity's unit box, projected along local -Y. */
export interface Decal {
    albedo?: string;
    normal?: string;
    /** rgb tint, a opacity. */
    color?: [number, number, number, number];
    albedo_strength?: number;
    normal_strength?: number;
    roughness?: number;
    roughness_strength?: number;
    angle_fade_deg?: number;
    fade_distance_m?: number;
    sort_order?: number;
    visible?: boolean;
    /** Item 176 procedural pattern: "" | "texture" | "crack" | "water_stain" | "moss" | "grime". */
    kind?: string;
    pattern_scale_m?: number;
    seed?: number;
    /** Trim sheet sub-rectangle (u0, v0, u1, v1). */
    uv_rect?: [number, number, number, number];
    /** ECR-G18: procedural pattern albedo moves toward stain_color (linear) by stain_mix 0-1 (0 = off). */
    stain_color?: Vec3;
    stain_mix?: number;
}
/** Local volumetric fog (valley fog, lake mist, smoke): the entity's unit box adds froxel fog density. */
export interface LocalFogVolume {
    /** "box" | "ellipsoid". */
    shape?: string;
    /** Extinction (1/m) at the volume's lowest point. */
    density?: number;
    albedo?: [number, number, number];
    /** 1/m fall-off with height above the lowest point (0 = uniform). */
    height_falloff?: number;
    edge_softness?: number;
    noise_strength?: number;
    noise_scale_m?: number;
    wind_mps?: [number, number, number];
    visible?: boolean;
}
/** Phase I-4 effects of one object, all off by default: dissolve / reveal (progress 0 intact .. 1 gone, glowing edge, stealth cloak, cutaway), engine fluid simulation as a material layer, see-through silhouette. */
export interface SurfaceFx {
    dissolve?: {
        enabled?: boolean;
        progress?: number;
        /** noise | fluid (the density of `SurfaceFx.fluid`) | sweep (along `direction`) | radial (from `origin`) | cutaway (hole between the camera and `target`, so walls stop hiding it) */
        mask?: "noise" | "fluid" | "sweep" | "radial" | "cutaway";
        /** object | world | uv: where noise and shapes live */
        space?: "object" | "world" | "uv";
        /** noise feature size (m; UV units with space = uv) */
        noise_scale_m?: number;
        /** 0-1 noise share of sweep / radial / cutaway */
        noise_amount?: number;
        /** sweep: this side goes last */
        direction?: [number, number, number];
        /** radial: centre in `space` */
        origin?: [number, number, number];
        /** sweep / radial start from the other end */
        invert?: boolean;
        /** cutaway: entity id to keep visible */
        target?: string;
        /** cutaway: hole radius at progress 1 */
        radius_m?: number;
        /** glowing band, share of the mask range */
        edge_width?: number;
        edge_color?: [number, number, number];
        /** HDR emissive of the band (feeds bloom) */
        edge_intensity?: number;
        /** 0-1: the dissolved part stays as a refracting cloak */
        stealth?: number;
        /** 0-1 how far the cloak bends the background */
        stealth_refraction?: number;
        /** the shadow dissolves with the object */
        cut_shadow?: boolean;
        seed?: number;
    };
    fluid?: {
        enabled?: boolean;
        /** ink (tiles) | smoke | fire (one upright plume) */
        source?: "ink" | "smoke" | "fire";
        /** 0 thin and curly .. 1 syrup; a change bakes another texture */
        viscosity?: number;
        /** playback rate; 0 freezes */
        speed?: number;
        /** texels per side of a frame: 32 | 64 | 128 | 256 */
        resolution?: number;
        seed?: number;
        /** linear colour where the fluid is bright */
        color_a?: [number, number, number];
        /** ... and where it is dark */
        color_b?: [number, number, number];
        /** HDR emissive multiplier (0 = lit albedo only) */
        intensity?: number;
        /** 0-1 cover over the base material */
        opacity?: number;
        /** repeats per UV unit (per metre with object / world) */
        tiling?: [number, number];
        /** UV per second */
        scroll?: [number, number];
        /** uv | object | world (triplanar) */
        space?: "uv" | "object" | "world";
        /** 0-1: fade the face-on part (shield rim) */
        fresnel?: number;
    };
    see_through?: {
        enabled?: boolean;
        color?: [number, number, number];
        intensity?: number;
        opacity?: number;
        /** screen-height share of a round window around `center`; 0 = whole screen */
        radius?: number;
        /** screen UV */
        center?: [number, number];
    };
}
/** Art style of the whole 3D image (first entity with it wins). photoreal = no pass. */
export interface RenderStyle {
    preset?: "photoreal" | "cel_shading" | "retro_3d" | "pixel_art" | "sketch" | "watercolor" | "1bit" | "wireframe";
    /** 0-1 blend over the photoreal image */
    strength?: number;
    /** 0-2 line strength */
    outline?: number;
    /** 0.25-4 stroke spacing (sketch), paper and wash size (watercolor) */
    pattern_scale?: number;
    /** retro_3d, pixel_art, 1bit: image lines; 0 = preset default */
    pixel_height?: number;
    /** light bands (cel), lightness steps (pixel_art), steps per channel (retro_3d); 0 = preset default */
    levels?: number;
    /** dark / line colour, linear RGB */
    ink?: [number, number, number];
    /** light / background colour, linear RGB */
    paper?: [number, number, number];
}
/** Phase I-4 screen effects (first entity with it wins), all off by default: layer reveal (3D image or frontend UI), refraction, fluid backdrop under the UI, look of scene / mode transitions. */
export interface ScreenFx {
    reveal?: {
        enabled?: boolean;
        progress?: number;
        /** scene (3D image) | ui (the frontend UI over the image) */
        layer?: "scene" | "ui";
        /** noise | fluid | sweep | radial */
        mask?: "noise" | "fluid" | "sweep" | "radial";
        /** What hides the layer: color | snapshot (the image frozen by screen_fx.snapshot or a transition) | fluid | scan (depth / normal hologram). The ui layer is always uncovered onto the image below it. */
        cover?: "color" | "snapshot" | "fluid" | "scan";
        cover_color?: [number, number, number];
        /** feature size, share of the screen height */
        noise_scale?: number;
        /** 0-1 noise share of sweep / radial */
        noise_amount?: number;
        /** sweep direction: 0 = left to right, 90 = top to bottom */
        angle_deg?: number;
        /** radial centre (screen UV) */
        center?: [number, number];
        invert?: boolean;
        edge_width?: number;
        edge_color?: [number, number, number];
        edge_intensity?: number;
        seed?: number;
    };
    distortion?: {
        enabled?: boolean;
        /** heat | underwater | glass */
        kind?: "heat" | "underwater" | "glass";
        /** scene | all (the frontend UI too) */
        layer?: "scene" | "all";
        /** 0-1 */
        strength?: number;
        /** pattern size multiplier */
        scale?: number;
        speed?: number;
        /** 0-1 colour fringes */
        dispersion?: number;
        /** screen UV x0, y0, x1, y1 */
        rect?: [number, number, number, number];
        /** fade at the rect border (UV); screen borders never fade */
        softness?: number;
        tint?: [number, number, number];
        /** 0-1 */
        tint_amount?: number;
    };
    backdrop?: {
        enabled?: boolean;
        source?: "ink" | "smoke" | "fire";
        viscosity?: number;
        speed?: number;
        resolution?: number;
        seed?: number;
        color_a?: [number, number, number];
        color_b?: [number, number, number];
        opacity?: number;
        /** repeats per screen height */
        tiling?: number;
        rect?: [number, number, number, number];
        softness?: number;
    };
    transition?: {
        enabled?: boolean;
        duration_s?: number;
        /** as RevealFx.mask */
        mask?: "noise" | "fluid" | "sweep" | "radial";
        /** 0-1 lens distortion, strongest half way */
        refraction?: number;
        noise_amount?: number;
        edge_width?: number;
        edge_color?: [number, number, number];
        edge_intensity?: number;
        center?: [number, number];
        /** Input action with the Hold trigger (yr.define trigger = "Hold"): the image charges up while it is held and a shockwave fires when the hold completes. Empty = none. */
        hold_action?: string;
    };
}
/** Item 176 light shaft card: sun beam inside the entity's unit box, light along local -Y. */
export interface LightShaft {
    color?: [number, number, number];
    intensity?: number;
    phase_g?: number;
    softness?: number;
    noise_strength?: number;
    near_fade_m?: number;
    /** Turn the box's local -Y to the sun every frame. */
    align_to_sun?: boolean;
    seed?: number;
    visible?: boolean;
}
/** Item 194 tactile mechanism (dynamic RigidBody + Collider): door / drawer / valve / cable_plug / prop. */
export interface Interactable {
    /** "prop" | "door" | "drawer" | "valve" | "cable_plug" */
    kind?: string;
    pivot?: Vec3;
    axis?: Vec3;
    limit_min?: number;
    limit_max?: number;
    friction?: number;
    target_turns?: number;
    socket?: string;
    snap_radius_m?: number;
    cable_length_m?: number;
    cable_anchor?: Vec3;
    max_grab_force_n?: number;
    closed_transmission_db?: number;
    enabled?: boolean;
    /** Live: door angle rad / drawer m / valve turns / plug distance m. */
    value?: number;
    /** Live: open / at target turns / connected. */
    done?: boolean;
}
/** Item 194 first-person grabber on the camera / character entity. */
export interface Interactor {
    enabled?: boolean;
    reach_m?: number;
    drag_m_per_px?: number;
    /** "spring" | "pd" */
    grab_mode?: string;
    spring_hz?: number;
    max_force_n?: number;
    break_distance_m?: number;
    throw_speed_mps?: number;
    /** Item 195: draw a two-bone IK arm while grabbing. */
    show_hand?: boolean;
    hand_material?: string;
}
/** Item 195 hydraulic piston: the cylinder aims +Y at target, child rod slides to reach it. */
export interface HydraulicPiston {
    target?: string;
    rod?: string;
    rod_offset_m?: number;
    enabled?: boolean;
    /** Live: base -> target distance (m). */
    extension?: number;
}
/** Item 195 motorized pressure door (Jolt slider motors, equalize / unlock / open sequence). */
export interface PressureDoor {
    leaf_a?: string;
    leaf_b?: string;
    axis?: Vec3;
    travel_m?: number;
    open_speed_mps?: number;
    motor_force_n?: number;
    motor_hz?: number;
    trigger?: string;
    /** "" | "open" | "close" */
    command?: string;
    equalize_s?: number;
    unlock_s?: number;
    bolts?: string[];
    bolt_travel_m?: number;
    steam?: string[];
    status_lights?: string[];
    status_lamps?: string[];
    enabled?: boolean;
    /** Live: locked | equalizing | unlocking | opening | open | closing */
    state?: string;
    state_time_s?: number;
    open_fraction?: number;
}
/** Item 195 XPBD cable / hose between two entities (render-only). */
export interface Cable {
    start?: string;
    end?: string;
    start_offset?: Vec3;
    end_offset?: Vec3;
    length_m?: number;
    segments?: number;
    radius_m?: number;
    material?: string;
    stretch_compliance?: number;
    bend_compliance?: number;
    damping?: number;
    substeps?: number;
    collide?: boolean;
    friction?: number;
    cast_shadows?: boolean;
    visible?: boolean;
}
/** Item 195 diegetic RTT terminal: MSDF text grid sampled by materials as rtt://<name>. */
export interface DiegeticScreen {
    name?: string;
    width?: number;
    height?: number;
    columns?: number;
    rows?: number;
    lines?: string[];
    text_color?: Vec3;
    accent_color?: Vec3;
    alert_color?: Vec3;
    background?: Vec3;
    brightness?: number;
    scanlines?: number;
    vignette?: number;
    cursor?: boolean;
    refresh_hz?: number;
    font?: string;
    enabled?: boolean;
}
/** Item 194 collision sounds: impulse-scaled one-shots at contacts. */
export interface ImpactAudio {
    enabled?: boolean;
    clip?: string;
    min_impulse?: number;
    full_impulse?: number;
    volume?: number;
    max_per_second?: number;
}
/** Item 181 dynamic weather: state + intensity drive sky, fog, wind, water, wetness, particles and audio. */
export interface Weather {
    /** "clear" | "fog" | "rain" | "wind" | "storm" */
    state?: string;
    intensity?: number;
    transition_s?: number;
    particles?: boolean;
    particle_density?: number;
    enabled?: boolean;
    /** Live blend weights (advanced by the simulation). */
    fog?: number;
    rain?: number;
    wind?: number;
    wetness?: number;
}
/** Item 196 navigation mesh + crowd: tiled Recast mesh over static box colliders, door leaves rebuild the tiles they touch. */
export interface AiNavigation {
    enabled?: boolean;
    cell_size_m?: number;
    cell_height_m?: number;
    agent_radius_m?: number;
    agent_height_m?: number;
    agent_climb_m?: number;
    tile_size_m?: number;
    /** "tiles" | "full" | "flags" */
    rebuild?: string;
    /** "rvo2" | "detour_crowd" | "none" */
    avoidance?: string;
    max_tiles_per_step?: number;
    dynamic_obstacles?: boolean;
    debug_draw?: boolean;
    debug_material?: string;
}
/** Item 196 AI director: tension pacing and approach permission of the stalkers. */
export interface AiDirector {
    enabled?: boolean;
    seed?: number;
    player?: string;
    wake_door?: string;
    tension_rise_per_s?: number;
    tension_decay_per_s?: number;
    proximity_radius_m?: number;
    peak_threshold?: number;
    peak_hold_s?: number;
    relax_s?: number;
    relax_distance_m?: number;
    hint_interval_s?: number;
    hint_radius_m?: number;
    footstep_sneak_db?: number;
    footstep_walk_db?: number;
    footstep_run_db?: number;
    sneak_speed_mps?: number;
    run_speed_mps?: number;
    door_db?: number;
    impact_db_min?: number;
    impact_db_max?: number;
    /** Live: dormant | build_up | peak | relax */
    phase?: string;
    tension?: number;
    phase_time_s?: number;
    hint_timer_s?: number;
    hints?: number;
    rng?: number;
}
/** Item 196 stalker: hears noises through the acoustic BVH, sees in a cone, walks the NavMesh. */
export interface AiStalker {
    enabled?: boolean;
    seed?: number;
    patrol?: string[];
    walk_speed_mps?: number;
    run_speed_mps?: number;
    radius_m?: number;
    hearing_threshold_db?: number;
    sight_range_m?: number;
    sight_fov_deg?: number;
    eye_height_m?: number;
    search_radius_m?: number;
    search_s?: number;
    lose_s?: number;
    catch_radius_m?: number;
    position_error_m?: number;
    patrol_pause_s?: number;
    body?: string;
    /** Live: dormant | patrol | investigate | search | chase | recover | return | retreat */
    state?: string;
    state_time_s?: number;
    target?: Vec3;
    last_known?: Vec3;
    last_heard_db?: number;
    awareness?: number;
    patrol_index?: number;
    heard?: number;
    catches?: number;
    gait_phase?: number;
    rng?: number;
}
/** Item 202 GPU-skinned character: walks `path` with warping, foot IK and URO (character.json from character.condition). */
export interface SkinnedCharacter {
    character?: string;
    enabled?: boolean;
    path?: Vec3[];
    loop?: boolean;
    speed_mps?: number;
    turn_rate_deg?: number;
    pause_s?: number;
    reach_at_end?: boolean;
    reach_contact_s?: number;
    foot_ik?: boolean;
    /** auto | full | half | quarter */
    lod?: string;
    /** two_bone | fabrik */
    ik_solver?: string;
    /** deform | rigid */
    twist?: string;
    material?: string;
    base_color?: [number, number, number, number];
    roughness?: number;
    metallic?: number;
    emissive?: Vec3;
    ray_traced?: boolean;
    /** QA: hold this clip (e.g. qa_overhead_twist) at pose_time_s; empty = state machine */
    pose_clip?: string;
    pose_time_s?: number;
    /** Item 204 soft tissue: "" (off) | all | comma list of face, biceps_l, biceps_r, belly */
    soft_tissue?: string;
    soft_activation?: number;
    soft_substeps?: number;
    garments?: string;
    /** Phase J-1 strand hair: "" (none) | .hair.json recipe | auto (the character's own) */
    hair?: string;
    /** Phase J-3 skin and eyes: "" (plain material) | .skin.json recipe */
    skin?: string;
    /** Phase J-4 face shape: "" (the mesh as it is) | .face.json preset */
    face?: string;
    /** Phase J-2b pose correctives of the character's .correctives.bin: strength 0..1 (0 = off) */
    pose_correctives?: number;
    /** Phase J-2b: clamp poses to anatomical joint ranges */
    joint_limits?: boolean;
    /** Phase J-2b: push arms out of the torso, pelvis and thighs */
    self_collision?: boolean;
    /** Live: idle | walk | stop | reach */
    state?: string;
    waypoint?: number;
    state_time_s?: number;
}
/** Item 202 VAT crowd: instanced vertex animation of a conditioned character. */
export interface VatCrowd {
    character?: string;
    clip?: string;
    enabled?: boolean;
    count?: number;
    extent?: [number, number];
    min_spacing_m?: number;
    seed?: number;
    fps?: number;
    playback?: number;
    material?: string;
    base_color?: [number, number, number, number];
    roughness?: number;
    metallic?: number;
}
)dts"
R"dts(/** Item 205 forensic scan mode: outlines ForensicScannable objects and sweeps a scan wave. */
export interface ForensicScan {
    active?: boolean;
    origin_camera?: boolean;
    origin?: Vec3;
    wave_speed_mps?: number;
    range_m?: number;
    outline_px?: number;
    xray?: boolean;
    /** id | jittered */
    mask?: string;
    wave_time_s?: number;
}
/** Item 205 object outlined by the forensic scan. */
export interface ForensicScannable {
    enabled?: boolean;
    label?: string;
    /** clue | evidence | hazard | person */
    category?: string;
    color?: Vec3;
    revealed?: boolean;
}
/** Item 205 3D analysis overlay: MSDF label and trajectory polyline. */
export interface ForensicOverlay {
    enabled?: boolean;
    text?: string;
    detail?: string;
    anchor_offset?: Vec3;
    color?: [number, number, number, number];
    trajectory?: Vec3[];
    line_width_px?: number;
}
/** Item 205 depth pre-pass Fresnel hologram of a mesh. */
export interface ForensicHologram {
    enabled?: boolean;
    mesh?: string;
    color?: Vec3;
    intensity?: number;
    fresnel_power?: number;
    scanline_density?: number;
    flicker?: number;
    prepass?: boolean;
}
/** Item 205 keyframe pose cache timeline (record | scrub). */
export interface ForensicTimeline {
    enabled?: boolean;
    record_hz?: number;
    duration_s?: number;
    /** record | scrub */
    mode?: string;
    time_s?: number;
}
/** Item 213: streamed chunked SDF voxel volume (Transvoxel LOD seams, MCP voxel.edit sphere edits). World space. */
export interface VoxelVolume {
    enabled?: boolean;
    shape?: "terrain" | "blob";
    voxel_size_m?: number;
    lod_count?: number;
    view_distance_m?: number;
    lod_split_factor?: number;
    y_range_m?: [number, number];
    seed?: number;
    base_height_m?: number;
    height_amplitude_m?: number;
    height_frequency?: number;
    height_octaves?: number;
    cave_frequency?: number;
    cave_threshold?: number;
    cave_depth_m?: number;
    blob_center?: [number, number, number];
    blob_radius_m?: number;
    blob_noise_m?: number;
    material?: string;
    color?: [number, number, number];
    roughness?: number;
    triplanar_tiling_m?: number;
    transition_width?: number;
    generate_collider?: boolean;
    friction?: number;
    layer?: number;
    workers?: number;
    debug_lod_colors?: boolean;
}
/** Item 205 Voronoi pre-fractured glass pane / prop. */
export interface Destructible {
    enabled?: boolean;
    /** glass | prop */
    kind?: string;
    /** box | mesh */
    source?: string;
    /** prefracture | runtime */
    fracture?: string;
    half_extents?: Vec3;
    pieces?: number;
    seed?: number;
    impact_point?: Vec3;
    impact_bias?: number;
    impulse?: number;
    density_kg_m3?: number;
    material?: string;
    broken?: boolean;
}
/** Item 208 clue / deduction graph driver with Blackboard hint escalation. */
export interface NarrativeDirector {
    enabled?: boolean;
    graph?: string;
    hint_thresholds_s?: Vec3;
    hint_failure_scale?: number;
    hint_min_scale?: number;
    hint_scans_per_level?: number;
    hint_highlight?: boolean;
    fired?: string[];
}
/** Item 208 entity bound to a narrative node (fired when scanned). */
export interface NarrativeClue {
    enabled?: boolean;
    node?: string;
    on_scan?: boolean;
}
/** Item 208 priority stack camera director with a sphere-cast spring arm. */
export interface CameraDirector {
    enabled?: boolean;
    target?: string;
    partner?: string;
    focus?: string;
    /** stack | fsm */
    mode?: string;
    /** explore | scan | dialogue */
    shot?: string;
    arm_length?: number;
    pivot_height?: number;
    probe_radius?: number;
    blend_s?: number;
    collide?: boolean;
    /** blend (cross-fade) | inertialize (keeps the camera's velocity and acceleration) */
    transition?: string;
    /** Explore framing: follow | side (fixed direction) | dolly (on dolly_points) */
    framing?: string;
    framing_fov_deg?: number;
    side_yaw_deg?: number;
    side_distance_m?: number;
    dolly_points?: [number, number, number][];
    dolly_closed?: boolean;
    dolly_damping?: number;
    /** half size, share of the half image: ignored motion */
    dead_zone?: [number, number];
    /** the target never leaves it; [0, 0] = zones off */
    soft_zone?: [number, number];
    zone_damping?: number;
    lookahead_s?: number;
    lookahead_max_m?: number;
    /** poles and stalks thinner than this do not push the arm */
    ignore_thin_m?: number;
    collide_mask?: number;
    /** the target dithers out closer than this; 0 = off */
    fade_start_m?: number;
    fade_end_m?: number;
}
/** Item 208 authored cutscene shot. */
export interface CameraShot {
    active?: boolean;
    priority?: number;
    fov_deg?: number;
    look_at?: string;
}
/** Phase K physical lens on a full-frame (36 x 24 mm) sensor. */
export interface CameraLens {
    enabled?: boolean;
    /** 24 | 35 | 50 | 85 | 135 are the usual primes */
    focal_mm?: number;
    f_stop?: number;
    focus_m?: number;
    /** follow focus ("" = focus_m) */
    focus_entity?: string;
    focus_pull_s?: number;
    /** 180 = film look, 0 = no motion blur */
    shutter_angle_deg?: number;
    depth_of_field?: boolean;
}
/** Phase K camera rig: carried-camera texture, shake, dynamic field of view, lens. Picture only: the Transform keeps the aim. */
export interface CameraRig {
    enabled?: boolean;
    /** game (slow motion slows the shake) | real; both stop while paused */
    clock?: string;
    /** locked | handheld (1-3 Hz) | steadicam | crane */
    move?: string;
    move_strength?: number;
    dutch_deg?: number;
    head_bob?: number;
    /** entity whose ground speed drives the bob and the dash ("" = the CameraDirector target) */
    walker?: string;
    vibration_deg?: number;
    vibration_hz?: number;
    dash_fov_deg?: number;
    dash_speed_mps?: number;
    aim?: boolean;
    aim_fov_deg?: number;
    shake_decay?: number;
    shake_hz?: number;
    shake_rotation_deg?: [number, number, number];
    shake_position_m?: [number, number, number];
    lens?: CameraLens;
}
/** Item 208 greybox telemetry heatmaps. */
export interface GreyboxTelemetry {
    enabled?: boolean;
    target?: string;
    sample_hz?: number;
    origin?: [number, number];
    cell_m?: number;
    cells_x?: number;
    cells_z?: number;
    gaze_range_m?: number;
}
/** Item 239 trigger volume: TriggerActor entities give Enter / Stay / Exit events. */
export interface TriggerVolume {
    enabled?: boolean;
    /** box | sphere */
    shape?: string;
    half_extents?: Vec3;
    radius?: number;
    require_tags?: string[];
    exclude_tags?: string[];
    mask?: number;
    one_shot?: boolean;
    cooldown_s?: number;
    /** *.yun.seq.json played on Enter */
    sequence?: string;
    spent?: boolean;
}
/** Item 239 capsule seen by TriggerVolume (feet at the Transform position). */
export interface TriggerActor {
    enabled?: boolean;
    radius?: number;
    height?: number;
    layer?: number;
}
)dts"
R"dts(
/** ECR-G01 terrain material layer: textures tile in world XZ every tiling_m meters. */
export interface TerrainLayer {
    albedo?: string;
    normal?: string;
    orm?: string;
    height?: string;
    tiling_m?: number;
    /** ECR-A02: proc:footsteps hardness 0-1 on this layer (splat-weighted; < 0 = not set). */
    footstep_hardness?: number;
}

/** Terrain-local XZ rectangle the terrain does not render (G-Buffer, shadows, SVT feedback).
 *  cut_collider also removes the whole heightfield cells inside it from the collider. */
export interface TerrainHole {
    min: [number, number];
    max: [number, number];
    cut_collider?: boolean;
}

/** ECR-G01/G02 heightfield terrain rooted at the entity position (no rotation / scale). */
export interface Terrain {
    heightmap: string;
    heightmap_width: number;
    heightmap_height: number;
    sample_spacing_m?: number;
    height_scale?: number;
    height_offset?: number;
    splatmaps?: string[];
    layers?: TerrainLayer[];
    /** Item 213: Terrain3D-style uint32 control map (.r32, one texel per heightmap sample); set = up to 32 layers, splatmaps ignored. */
    control_map?: string;
    cliff_layer?: number;
    cliff_slope_threshold?: number;
    blend_depth?: number;
    macro_albedo?: string;
    virtual_texture_pack?: string;
    /** Detail normal over the whole terrain (same UV as macro_albedo): RGBA8 tangent normal over the heightmap, R = +X, G = +Z, B = up. */
    macro_normal?: string;
    /** 0..1 (default 1): scale of the macro_normal tangent xy. */
    macro_normal_strength?: number;
    /** Cliff-layer normal triplanar tile size (m) on cliff slopes at every distance; default 0 = off. */
    steep_detail_tiling_m?: number;
    /** 0..1 (default 1). */
    steep_detail_strength?: number;
    detail_fade_start_m?: number;
    detail_fade_end_m?: number;
    /** Near-field macro tint 0..1 (default 0 = off): layers keep their detail, averaged to the macro color. */
    macro_tint_strength?: number;
    /** Texel floor (m) of the tint's macro color; 0 = the macro resolution. */
    macro_tint_blur_m?: number;
    /** Layer anti-tiling (default false): noise-picked UV offsets break the tile repetition. */
    anti_tiling?: boolean;
    /** Block-compress the layer arrays (default false): BC3 albedo + height, BC1 normal / ORM, ~1/6 VRAM. */
    compress_layers?: boolean;
    /** At most 8. */
    holes?: TerrainHole[];
    clipmap_cell_m?: number;
    clipmap_levels?: number;
    visible?: boolean;
    cast_shadows?: boolean;
    generate_collider?: boolean;
    friction?: number;
    layer?: number;
}

export interface ScriptContext<TProps = Record<string, unknown>> {
    readonly entityId: number;
    readonly props: TProps;
    getTransform(): Transform;
    /** True while the key is held, e.g. "w", "a", "space", "left". Always false headless. */
    isKeyDown(key: string): boolean;
    /** Pointer in window client coordinates; buttons is a bit mask (1 left, 2 right, 4 middle);
     *  wheelX/wheelY are this update's scroll notches (+y = away from the user); dx/dy are the
     *  relative motion since the previous frame (valid while the mouse is locked). All 0 headless. */
    getMouse(): {
        x: number;
        y: number;
        buttons: number;
        wheelX: number;
        wheelY: number;
        dx: number;
        dy: number;
    };
    /** True while the button is held: 0/"left", 1/"right", 2/"middle". Always false headless. */
    isMouseDown(button: 0 | 1 | 2 | "left" | "right" | "middle"): boolean;
    /** Scroll notches delivered since the previous update (+y = away from the user). */
    getWheel(): { x: number; y: number };
    /** Read-only Transform of another entity by scene id (e.g. "hero_drone"); undefined if absent. */
    findTransform(entityId: string): Transform | undefined;
    setTransform(transform: Transform): void;
    getName(): string;
    log(message: string): void;
    /** Shows/hides this entity's MeshRenderer. */
    setVisible(visible: boolean): void;
    /** Sets this entity's Camera vertical field of view in degrees. */
    setCameraFov(fovDeg: number): void;
    /** Updates this entity's PointLight. */
    setLight(opts: { color?: Vec3; intensity?: number; radius?: number }): void;
    /** Enables/disables this entity's ParticleEmitter. */
    setParticleEnabled(enabled: boolean): void;
    /** Updates this entity's WindSettings: direction [x, z] (normalized), strength, gust (>= 0). */
    setWind(opts: { direction?: [number, number]; strength?: number; gust?: number }): void;
    /** Plays a one-shot clip at this entity. */
    playSound(clip: string, opts?: { volume?: number; pitch?: number }): void;
    /** Starts/stops this entity's AudioSource voice. */
    setAudioPlaying(playing: boolean): void;
    /** Ambience mixer parameters read by AmbientLayer / AmbientOneShot ("altitude" is built in). */
    readonly audio: ScriptAudio;
    /** Requests relative (locked, hidden) mouse mode. Ignored headless. */
    setMouseLocked(locked: boolean): void;
    /** Draws/updates HUD text `id` at window pixel (x, y). Ignored headless. */
    hudText(
        id: string,
        text: string,
        x: number,
        y: number,
        opts?: { size?: number; color?: [number, number, number, number] }
    ): void;
    /** Removes HUD text `id`, or all HUD text when omitted. */
    hudClear(id?: string): void;
    /** Moves this entity's CharacterController next physics step: horizontal m/s (y ignored).
     *  `jump` = initial up speed (m/s); buffered and coyote-time aware. No call = no input. */
    moveCharacter(velocity: Vec3, opts?: { jump?: number }): void;
    /** This entity's character state after the last physics step; undefined without one. */
    getCharacterState():
        | { grounded: boolean; onSteepSlope: boolean; velocity: Vec3; groundNormal: Vec3 }
        | undefined;
    /** Enables/disables this entity's CharacterController (disabled: Transform is script-owned). */
    setCharacterEnabled(enabled: boolean): void;
    /** Closest non-trigger collider hit (this entity excluded). `entity` is a scene id usable
     *  with findTransform / setHighlight. layerMask matches Collider.layer (default all). */
    raycast(
        origin: Vec3,
        dir: Vec3,
        maxDist: number,
        layerMask?: number
    ): { hit: boolean; entity?: string; point?: Vec3; normal?: Vec3; distance?: number };
    /** Scene ids of non-trigger colliders overlapping the sphere (this entity excluded), sorted. */
    overlapSphere(center: Vec3, radius: number, layerMask?: number): string[];
    /** Render-only rim highlight of any entity by scene id (not saved with the scene). */
    setHighlight(entityId: string, on: boolean, opts?: { color?: Vec3; intensity?: number }): void;
    /** Per-project save slots (%LOCALAPPDATA%/<project>/saves). Not connected headless/MCP/--scene. */
    readonly save: ScriptSave;
    /** Per-project user settings (%LOCALAPPDATA%/<project>/settings.json). */
    readonly settings: ScriptSettings;
    /** Named input actions over keyboard, mouse and gamepad. Headless: false / 0 / "keyboard_mouse". */
    readonly input: ScriptInput;
    /** Escape closes the player while true (default). Set false to handle Escape yourself
     *  (menus, rebind cancel); the game must then offer its own way to quit(). */
    setQuitOnEscape(enabled: boolean): void;
    /** Closes the player normally after the current frame. */
    quit(): void;
    /** Game speed 0..4 (finite; 1 on scene load). 0 pauses physics, animation, particles and
     *  onFixedUpdate; onUpdate keeps running with dt = 0 (move free cameras with unscaledDt).
     *  Code that moves things without multiplying by dt keeps moving while paused. */
    setTimeScale(scale: number): void;
    readonly timeScale: number;
    /** Real seconds this update stands for (also while paused). */
    readonly unscaledDt: number;
    /** First PostProcessVolume in the scene (copy), undefined without one. */
    getPostProcess(): PostProcessVolume | undefined;
    /** Updates fields of the first PostProcessVolume. False (nothing changed) without a volume,
     *  for unknown fields or out-of-range values. Restore the original values yourself. */
    setPostProcess(values: Partial<PostProcessVolume>): boolean;
    /** Render-only camera-space offset of this Camera entity (head-bob, shake). The Transform,
     *  physics and raycast aiming are unaffected. Not saved; zero/omitted clears it. */
    setCameraOffset(offset: { position?: Vec3; rotationDeg?: Vec3 }): void;
    /** Queues a PNG of the next frame (width/height 16..8192, format "png", hideUI default true)
     *  into the user's Pictures/<project> folder (YR_USER_DATA_DIR/<project>/screenshots when
     *  set). False when invalid, another capture is pending or no project is connected. */
    captureScreenshot(opts?: {
        width?: number;
        height?: number;
        format?: "png";
        hideUI?: boolean;
    }): boolean;
    /** Declarative HUD drawn by the player over the frame (and into captures unless hideUI).
     *  Not connected headless: calls are accepted and ignored. */
    readonly ui: ScriptUi;
    /** Item 221 latent waits (Promises resolved by the host once per update step, before onUpdate):
     *  `await ctx.coro.wait(0.5)`. Pending waits are dropped (never resolve) when this entity's
     *  script is detached or the entity is destroyed. */
    readonly coro: ScriptCoro;
    /** ECR-G03 foliage counters (headless included). Instance counters come from the last GPU
     *  readback (a few frames behind, depending on GPU completion); drawCalls / shadowDrawCalls
     *  from the last recorded frame. Updated after each rendered frame, so the first onUpdate after
     *  a scene load still sees the previous values. valid is false without drawable foliage or
     *  before the first readback of the current instance data. */
    getFoliageStats(): FoliageStats;
}

/** ctx.getFoliageStats(): instance counts (LOD counts include fade bands twice) and indirect draws. */
export interface FoliageStats {
    valid: boolean;
    totalInstances: number;
    visibleInstances: number;
    /** totalInstances - visibleInstances (distance, frustum and Hi-Z occlusion). */
    culledInstances: number;
    lod0Instances: number;
    lod1Instances: number;
    impostorInstances: number;
    phase1Rejected: number;
    phase2Recovered: number;
    shadowCasters: number;
    drawCalls: number;
    shadowDrawCalls: number;
}

export interface ScriptAudio {
    /** Sets a mixer parameter (e.g. "rain", "time_of_day"); value must be finite. */
    setParameter(name: string, value: number): void;
}

/** Writes are synchronous and flushed to disk: call on checkpoints/menus, never every onUpdate
 *  (hooks are limited to 250 ms). Slots match ^[A-Za-z0-9_-]{1,64}$; payload max 1 MiB JSON. */
export interface ScriptSave {
    /** Atomically replaces `slot` with JSON(data) tagged with `version` (default 1). */
    write(slot: string, data: unknown, opts?: { version?: number }): boolean;
    /** undefined when missing or unreadable. An older save is passed through `migrate` once
     *  (or returned as-is without it); a save newer than `version` (default 1) throws a
     *  RangeError and the file is left untouched. */
    read<T = unknown>(
        slot: string,
        opts?: { version?: number; migrate?: (data: unknown, fromVersion: number) => T }
    ): T | undefined;
}

/** Engine-applied keys (out-of-range values are rejected, also when hand-edited):
 *  input.mouse_sensitivity, input.gamepad_sensitivity (0.01..100), input.invert_y,
 *  input.bindings, input.toggle_actions (Button action names that latch instead of hold),
 *  audio.master_volume (0..1), video.window_mode ("windowed" | "borderless" | "fullscreen"),
 *  video.width / video.height (16..16384; also the size at the next launch unless
 *  --width/--height are given), video.vsync, video.max_fps (0 = unlimited or 30..360),
 *  ui.scale (0.5..2), accessibility.color_filter ("off" | "protanopia" | "deuteranopia" |
 *  "tritanopia"), accessibility.color_filter_mode ("simulate" | "correct"),
 *  accessibility.color_filter_strength (0..1), accessibility.motion_blur (false forces it off),
 *  subtitle.enabled, subtitle.size (12..96), subtitle.background_opacity (0..1) apply
 *  immediately; video.preset is stored only. Any other key is free-form JSON for the game. */
export interface ScriptSettings {
    /** Stored value, or `fallback` when missing, not connected or of a different type. */
    get<T>(key: string, fallback: T): T;
    /** Persists `value` (JSON); false when not connected or out of range for a known key. */
    set(key: string, value: unknown): boolean;
}

export type InputContextName = "movement" | "ui" | "photo";
export type InputDeviceKind = "keyboard_mouse" | "gamepad";

/** Bindings: "key:w", "key:shift", "mouse:left", "mouse:x", "pad:a", "pad:righttrigger",
 *  "pad:leftx", "pad:leftx+". A leading "-" negates axis/delta values ("-key:a"). */
export interface InputActionDef {
    /** button (held/pressed), axis ([-1, 1]) or delta (look movement per step). Default button. */
    kind?: "button" | "axis" | "delta";
    bindings: string[];
}

export interface ScriptInput {
)dts"
R"dts(    /** Registers default bindings of a context (idempotent; saved user rebinds stay on top). */
    define(context: InputContextName, actions: Record<string, InputActionDef>): void;
    /** One context is active; buttons held at the switch must be released first. */
    setContext(context: InputContextName): void;
    /** True while held. */
    action(name: string): boolean;
    /** True on the step the action went down. */
    actionPressed(name: string): boolean;
    /** Axis value in [-1, 1], or this step's delta (sensitivity / invert_y applied). */
    actionAxis(name: string): number;
    lastInputDevice(): InputDeviceKind;
    /** Effective bindings, e.g. for button prompts. */
    bindingsOf(name: string): string[];
    /** Captures the next key/button as the new binding and saves it; Escape cancels.
     *  `replace` names the binding to swap (default: same device family). */
    startRebind(context: InputContextName, name: string, replace?: string): void;
    isRebinding(): boolean;
    /** Drops all saved rebinds. */
    resetBindings(): void;
    /** Rumbles the last used gamepad; motors in [0, 1], duration up to 10000 ms. */
    rumble(low: number, high: number, ms: number): void;
}

/** Compass / minimap marker. */
export interface UiMarker {
    worldPos: Vec3;
    color?: [number, number, number, number];
    label?: string;
}

/** One node of a ctx.ui tree. Lengths are virtual pixels of a 1920x1080 screen, scaled by
 *  min(width / 1920, height / 1080) * ui.scale; anchor and pivot are 0..1 fractions of the
 *  parent and own rect (pivot defaults to anchor, so [1, 1] hugs the bottom-right corner).
 *  Limits: depth 16, 512 nodes, 256 KiB of JSON, finite numbers; a bad tree is rejected and the
 *  previous one with that id stays. */
export interface UiNode {
    type:
        | "panel"
        | "stack"
        | "text"
        | "image"
        | "compass"
        | "minimap"
        | "viewfinder"
        | "subtitle"
        | "worldPrompt";
    anchor?: [number, number];
    pivot?: [number, number];
    offset?: [number, number];
    /** 0 = automatic (content size or the widget default). */
    size?: [number, number];
    padding?: number;
    /** stack: spacing between children; direction "row" | "column" (default). */
    gap?: number;
    direction?: "row" | "column";
    /** stack: cross-axis alignment; text: horizontal alignment. */
    align?: "start" | "center" | "end";
    /** RGBA 0..1: text / tint / marker color. */
    color?: [number, number, number, number];
    background?: [number, number, number, number];
    cornerRadius?: number;
    /** text, subtitle, worldPrompt (UTF-8; up to 4096 bytes). */
    text?: string;
    fontSize?: number;
    /** 0 = no wrapping. */
    wrapWidth?: number;
    /** image / minimap: PNG relative to the scene folder ("..", absolute paths rejected). */
    image?: string;
    /** worldPrompt: projected every frame; behind the camera or off screen it sticks to the
     *  screen edge with an arrow (clampToEdge, default true). Fades out between fadeStart and
     *  fadeEnd metres (defaults 15 / 25). */
    worldPos?: Vec3;
    fadeStart?: number;
    fadeEnd?: number;
    clampToEdge?: boolean;
    /** minimap: world XZ rectangle covered by the image (north = -Z is up). */
    worldMin?: [number, number];
    worldMax?: [number, number];
    /** compass: visible heading range in degrees (default 180; north = -Z). */
    fovDeg?: number;
    /** viewfinder: rule-of-thirds grid and level line (default true). */
    grid?: boolean;
    horizon?: boolean;
    markers?: UiMarker[];
    children?: UiNode[];
}

export interface ScriptCoro {
    /** Resolves `frames` update steps later (default 1) with the script frame number. */
    nextFrame(frames?: number): Promise<number>;
    /** Resolves after `seconds` of game time (time scale applies), or of real time when unscaled.
     *  wait(0) yields one step. */
    wait(seconds: number, unscaled?: boolean): Promise<number>;
    /** Resolves on the first update step where predicate() is true (checked once per step). */
    until(predicate: () => boolean): Promise<number>;
    /** Drops this entity's pending waits (they never resolve). */
    cancelAll(): void;
    /** Pending waits of this entity. */
    pending(): number;
    /** Script clock: update steps since start / game seconds since start. */
    frame(): number;
    time(): number;
}

export interface ScriptUi {
    /** Shows or replaces tree `id` (draw order = first draw order). False when the tree is too
     *  large or the queue is full; validation errors are logged by the player. */
    draw(id: string, tree: UiNode): boolean;
    remove(id: string): void;
    /** Removes every tree (toasts finish on their own). */
    clear(): void;
    /** Short message stacked at the top-right, faded out after `seconds` (0.5..30, default 3). */
    toast(text: string, opts?: { seconds?: number }): boolean;
}

export type Entity<TProps = Record<string, unknown>> = ScriptContext<TProps>;

export type OnInitHook<TProps = Record<string, unknown>> = (
    ctx: ScriptContext<TProps>,
    props: TProps
) => void;

export type OnFixedUpdateHook<TProps = Record<string, unknown>> = (
    ctx: ScriptContext<TProps>,
    fixedDt: number,
    props: TProps
) => void;

export type OnUpdateHook<TProps = Record<string, unknown>> = (
    ctx: ScriptContext<TProps>,
    dt: number,
    props: TProps
) => void;

export type OnDestroyHook<TProps = Record<string, unknown>> = (
    ctx: ScriptContext<TProps>,
    props: TProps
) => void;

export type OnHotReloadHook<TProps = Record<string, unknown>> = (
    ctx: ScriptContext<TProps>,
    props: TProps
) => void;

export interface ScriptHooks<TProps = Record<string, unknown>> {
    onInit?: OnInitHook<TProps>;
    onFixedUpdate?: OnFixedUpdateHook<TProps>;
    onUpdate?: OnUpdateHook<TProps>;
    onDestroy?: OnDestroyHook<TProps>;
    onHotReload?: OnHotReloadHook<TProps>;
}

export declare const Log: {
    info(message: string): void;
    warn(message: string): void;
    error(message: string): void;
};

export declare function vec3(x?: number, y?: number, z?: number): Vec3;
export declare function addVec3(a: Vec3, b: Vec3): Vec3;
export declare function scaleVec3(v: Vec3, scalar: number): Vec3;

/** Frame-rate independent smoothing: closes half of the gap to `target` every `halfLife`
 *  seconds (same result at 30/60/144 Hz). dt <= 0 keeps `current`; halfLife <= 0 snaps. */
export declare function damp(current: number, target: number, halfLife: number, dt: number): number;
export declare function dampVec3(current: Vec3, target: Vec3, halfLife: number, dt: number): Vec3;
/** Shortest signed difference b - a in degrees, in [-180, 180). */
export declare function deltaAngleDeg(a: number, b: number): number;
/** Smoothstep easing for camera tracks. */
export declare function easeInOut(u: number): number;
/** Unit forward (-Z) of a yaw/pitch camera in degrees (YXZ order, like Transform). */
export declare function forwardFromYawPitch(yawDeg: number, pitchDeg: number): Vec3;

/** Player-facing camera toggles; every effect can be switched off on its own. */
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
export declare const defaultCameraFeelOptions: Readonly<CameraFeelOptions>;
/** Reads camera.spring_arm / head_bob / head_bob_strength / fov_kick / spline_shake from
 *  ctx.settings (defaults when missing or not connected). */
export declare function loadCameraFeelOptions(ctx: ScriptContext<any>): CameraFeelOptions;

export interface SpringArmOptions {
    /** Rest length in metres. */
    length: number;
    /** Half-size of the probe square around the centre ray (default 0.2). */
    probeRadius?: number;
    /** Shortest arm length (default 0.2). */
    minLength?: number;
    /** Collider layers that block the camera (default all). */
    layerMask?: number;
    /** Half-life of growing back after an obstacle is gone (default 0.15; shrinking is instant). */
    returnHalfLife?: number;
}
/** Third-person boom: five rays (centre + four probe corners) from the pivot along `back`. */
export declare class SpringArm {
    length: number;
    probeRadius: number;
    minLength: number;
    layerMask: number | undefined;
    returnHalfLife: number;
    /** Current arm length after collision and easing. */
    current: number;
    constructor(opts: SpringArmOptions);
    /** Collision-limited arm length for this frame (no easing). */
    probe(ctx: ScriptContext<any>, pivot: Vec3, back: Vec3): number;
    /** Camera position: obstacles shorten the arm at once, it grows back with returnHalfLife
     *  (instantly when `smooth` is false). */
    update(ctx: ScriptContext<any>, pivot: Vec3, back: Vec3, dt: number, smooth?: boolean): Vec3;
}

export interface HeadBobOptions {
    /** Metres walked per left-right cycle (default 1.4). */
    stepLength?: number;
    /** Vertical amplitude in metres (default 0.035). */
    amplitude?: number;
    /** Lateral sway in metres (default 0.02). */
    sway?: number;
    /** Roll in degrees (default 0.5). */
    rollDeg?: number;
    /** Fade in/out half-life (default 0.08). */
    halfLife?: number;
}
/** Walk bob driven by distance travelled, applied with ctx.setCameraOffset (render-only). */
export declare class HeadBob {
    stepLength: number;
    amplitude: number;
    sway: number;
    rollDeg: number;
    halfLife: number;
    phase: number;
    weight: number;
    constructor(opts?: HeadBobOptions);
    /** `speed`: horizontal ground speed in m/s (0 while airborne). Returns the applied offset. */
    update(
        ctx: ScriptContext<any>,
        speed: number,
        dt: number,
        options?: Pick<CameraFeelOptions, "headBob" | "headBobStrength">
    ): { position: Vec3; rotationDeg: Vec3 };
}

/** FOV kick: impulses (landing, hit) plus a sustained offset (sprint), both eased. */
export declare class FovKick {
    baseFovDeg: number;
    maxKickDeg: number;
    halfLife: number;
    sustained: number;
    current: number;
    impulse: number;
    constructor(baseFovDeg: number, opts?: { maxKickDeg?: number; halfLife?: number });
    kick(deg: number): void;
    setSustained(deg: number): void;
    /** Applies and returns the field of view (base only when `enabled` is false). */
    update(ctx: ScriptContext<any>, dt: number, enabled?: boolean): number;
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
/** Catmull-Rom camera rail (keys sorted by t; a later key with the same t wins; non-finite keys
 *  dropped). Rotations take the shortest way. */
export declare class CameraTrack {
    readonly keys: CameraKey[];
    loop: boolean;
    ease: (u: number) => number;
    /** Handheld shake amplitude in degrees (0 = off). */
    shakeDeg: number;
    constructor(keys: CameraKey[], opts?: { loop?: boolean; ease?: (u: number) => number; shakeDeg?: number });
    readonly duration: number;
    /** Pose at `time` seconds (clamped, or wrapped when looping); undefined without keys. */
    sample(time: number, shake?: boolean): CameraSample | undefined;
    /** Moves this script's camera to the pose at `time` (scale kept). False without keys. */
    apply(ctx: ScriptContext<any>, time: number, options?: Pick<CameraFeelOptions, "splineShake">): boolean;
}

declare global {
    function __yr_get_transform(entityId: number): Transform;
    function __yr_set_transform(entityId: number, transform: Transform): void;
    function __yr_get_name(entityId: number): string;
    function __yr_log(message: string): void;
}
)dts";

} // namespace

Result<void> generate_yunreal_dts(const std::filesystem::path& output_dts_path) {
    try {
        if (output_dts_path.empty()) {
            return make_error(ErrorCode::InvalidArgument, "Output .d.ts path cannot be empty");
        }
        if (output_dts_path.has_parent_path()) {
            std::error_code ec;
            std::filesystem::create_directories(output_dts_path.parent_path(), ec);
            if (ec) {
                return make_error(ErrorCode::IoError,
                                  "Failed to create directory for .d.ts output: " +
                                      path_to_utf8(output_dts_path),
                                  ec.message());
            }
        }

        std::ofstream out(output_dts_path, std::ios::out | std::ios::trunc | std::ios::binary);
        if (!out.is_open()) {
            return make_error(ErrorCode::IoError,
                              "Failed to open .d.ts output file for writing: " +
                                  path_to_utf8(output_dts_path));
        }

        out.write(kYunRealSdkDts.data(), static_cast<std::streamsize>(kYunRealSdkDts.size()));
        if (!out) {
            return make_error(ErrorCode::IoError,
                              "Failed to write .d.ts output file: " + path_to_utf8(output_dts_path));
        }
        return {};
    } catch (const std::exception& e) {
        return make_error(ErrorCode::IoError,
                          "Unexpected exception while generating SDK .d.ts",
                          e.what());
    }
}

} // namespace yr::script::detail
