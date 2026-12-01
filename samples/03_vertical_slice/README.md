# YunReal 03 Vertical Slice — 플레이 가능한 3D 아레나 데모

`samples/03_vertical_slice`는 YunReal 엔진의 캐노니컬 텍스트 스키마(`.yun.scene.json`, `.yun.prefab.json`, `.yun.mat.json`), Phase 1~3 ECS 컴포넌트(렌더링, 물리, 오디오, 애니메이션, GPU 파티클), 그리고 TypeScript/QuickJS-NG 스크립팅 파이프라인을 통합 검증하기 위해 제작된 3D 버티컬 슬라이스 샘플입니다.

## 플레이 방법

```powershell
powershell -ExecutionPolicy Bypass -File scripts/run.ps1 -App player
```

- **목표**: 60초 안에 오브 3개(`orb_alpha`, `orb_beta`, `orb_gamma`)를 모두 드론으로 수집합니다.
- **조작**: `W A S D` 또는 방향키로 드론 순회 궤도의 중심을 옮깁니다. 드론이 오브에 닿으면(반경 0.6) 수집됩니다.
- **종료**: `Esc` 또는 창 닫기.
- 입력이 없으면 드론은 아레나 중앙에서 순회만 하며 오브를 수집하지 않습니다. 진행 상황(`orbs N/3`, `ARENA CLEARED`, `time up`)은 콘솔 로그로 출력됩니다.
- 헤드리스/MCP(`sim.step`) 실행에는 키 입력이 없으므로 시뮬레이션은 결정론적으로 유지됩니다.

## 디렉터리 구조

```text
samples/03_vertical_slice/
├── README.md
├── materials/
│   ├── arena_floor.yun.mat.json       # 매트 슬레이트 콘크리트 바닥 머티리얼
│   ├── crate_wood.yun.mat.json        # 동적 물리 크레이트용 우드 머티리얼
│   ├── energy_orb.yun.mat.json        # 시안 에너지 수집 오브 머티리얼
│   ├── hero_chrome.yun.mat.json       # 히어로 드론용 고광택 크롬 머티리얼
│   └── wall_concrete.yun.mat.json     # 외벽 및 장애물 기둥용 콘크리트 머티리얼
├── prefabs/
│   ├── base_prop.yun.prefab.json      # 기본 아레나 소품 프리팹 (상속 베이스)
│   ├── collectible_orb.yun.prefab.json# base_prop 상속 + 자식 엔티티(orb_halo_core) 포함
│   └── hero_drone.yun.prefab.json     # 히어로 드론 프리팹 + 자식 비콘 라이트(drone_beacon)
├── scenes/
│   └── arena.yun.scene.json           # 메인 3D 아레나 씬 (버전 1.0)
└── scripts/
    ├── player_controller.ts           # 히어로 드론의 결정적 전진·회피 궤적 제어
    ├── orb_spinner.ts                 # 수집 오브의 회전 및 상하 부유(Math.sin) 애니메이션
    └── game_rules.ts                  # 아레나 매치 상태 및 체크포인트 진행 규칙
```

## 씬 구성 (`scenes/arena.yun.scene.json`)

- **전역 설정 (`settings`)**:
  - `fixed_dt`: `0.016666667` (60Hz 고정 물리 스텝)
  - `seed`: `42` (결정적 시뮬레이션 시드)
  - `render_graph`: `shaders/rdg/default_pbr.yun.rdg.json`
  - `gravity`: `[0.0, -9.81, 0.0]`
- **주요 엔티티 및 컴포넌트**:

| 엔티티 ID | 역할 | 부착 컴포넌트 |
| --- | --- | --- |
| `main_camera` | 메인 시점 카메라 및 공간 음향 리스너 | `Transform`, `Camera` (`primary: true`), `AudioListener` |
| `sun_main` | 주 태양광(그림자 투사) | `Transform`, `DirectionalLight` (`cast_shadows: true`) |
| `sky_env` | 대기 산란 및 포스트프로세스 볼륨 | `SkyAtmosphere`, `PostProcessVolume` (Bloom, TAA, Volumetric Fog, Exposure, GTAO) |
| `arena_floor` | 아레나 바닥 평면 (`14m x 12m`) | `Transform`, `MeshRenderer`, `RigidBody` (`static`), `Collider` (`box`) |
| `wall_north`, `wall_west`, `wall_east`, `wall_south_curb` | 아레나 외벽 및 남측 낮은 연석 | `Transform`, `MeshRenderer`, `RigidBody` (`static`), `Collider` (`box`) |
| `obstacle_pillar_left`, `obstacle_pillar_right` | 아레나 내부 장애물 기둥 2종 | `Transform`, `MeshRenderer`, `RigidBody` (`static`), `Collider` (`box`) |
| `hero_drone` | 플레이어/히어로 드론 | `Transform`, `MeshRenderer`, `RigidBody` (`kinematic`, 스크립트가 포즈를 소유), `Collider` (`sphere`), `ScriptComponent` (`scripts/player_controller.ts`), `AnimationPlayer`, `ParticleEmitter`, `AudioSource` (`tone:220`) |
| `orb_alpha`, `orb_beta`, `orb_gamma` | 회전·부유 수집 오브 3종 | `Transform`, `MeshRenderer`, `PointLight`, `RigidBody` (`kinematic`), `Collider` (`sphere`, `is_trigger: true`), `ScriptComponent` (`scripts/orb_spinner.ts`), `ParticleEmitter`, `AudioSource` (`tone:523.25` / `659.25` / `783.99`) |
| `crate_dynamic_a`, `crate_dynamic_b` | 동적 물리 크레이트 2종 | `Transform`, `MeshRenderer`, `RigidBody` (`dynamic`), `Collider` (`box`), `AudioSource` |
| `arena_rules` | 아레나 상태 진행 컨트롤러 | `Transform`, `ScriptComponent` (`scripts/game_rules.ts`) |

## 프리팹 상속 구조 (`prefabs/`)

- `base_prop.yun.prefab.json`: 기본 `Transform`, `MeshRenderer`, `RigidBody`, `Collider`를 정의하는 베이스 소품 프리팹입니다.
- `collectible_orb.yun.prefab.json`: `base_prefab: "base_prop.yun.prefab.json"`으로 기본 소품 정의를 상속하고 에너지 오브용 `PointLight`, `ScriptComponent`, `ParticleEmitter`, `AudioSource`를 오버라이드하며 자식 엔티티 `orb_halo_core`를 포함합니다.
- `hero_drone.yun.prefab.json`: 플레이어 히어로 드론 루트와 상단 비콘 자식 엔티티 `drone_beacon`을 정의합니다.

## 스크립트 구조 (`scripts/`)

모든 TypeScript 스크립트는 `@yunreal/sdk` 타입 정의(`sdk/ts/yunreal.d.ts`)와 QuickJS-NG 라이프사이클 훅 시그니처(`onInit`, `onFixedUpdate`, `onUpdate`, `onHotReload`, `onDestroy`)를 준수합니다.

- `player_controller.ts`: `onInit`에서 초기 상태를 등록하고 `onUpdate`에서 결정적 전진·회피 궤적(아레나 경계 내 클램핑 포함)과 진행 방향 요(Yaw)·뱅크 롤(Roll)을 계산해 `ctx.setTransform()`으로 반영합니다.
- `orb_spinner.ts`: `props_json`의 `spinSpeedDeg`, `bobAmplitude`, `bobFrequency`, `phaseOffset`을 사용해 `Math.sin` 기반 상하 부유와 Y축 회전을 `Transform`에 반영합니다.
- `game_rules.ts`: `onInit`, `onFixedUpdate`, `onUpdate`를 통해 매치 상태(`ready` → `active` → `completed`), 고정 스텝 카운터, 체크포인트 경과를 결정적으로 추적합니다.

## 빌드 및 검증 방법

### 1. 프로젝트 빌드

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-debug
```

### 2. 씬 스키마 검증 (`validate`)

```powershell
.\build\windows-msvc-debug\apps\yunreal_cli\yunreal_cli.exe validate --scene samples/03_vertical_slice/scenes/arena.yun.scene.json
```

### 3. 엔티티·컴포넌트 검사 (`inspect`)

```powershell
.\build\windows-msvc-debug\apps\yunreal_cli\yunreal_cli.exe inspect --scene samples/03_vertical_slice/scenes/arena.yun.scene.json
```

### 4. 헤드리스 Vulkan 렌더링 검증 (`render`)

```powershell
.\build\windows-msvc-debug\apps\yunreal_cli\yunreal_cli.exe render --scene samples/03_vertical_slice/scenes/arena.yun.scene.json --out build/tmp_vertical_slice_render --width 256 --height 144 --aov lit
```

> Vulkan Loader가 레지스트리에서 ICD를 자동 탐색하지 못하는 환경에서는 프로세스 범위로 `$env:VK_ICD_FILENAMES`를 지정해 실행합니다.

### 5. TypeScript 정적 타입 검사

```powershell
.\sdk\ts\node_modules\.bin\tsc.cmd -p sdk/ts/tsconfig.json --noEmit
```
