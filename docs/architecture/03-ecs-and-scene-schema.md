# 03. ECS (`Flecs`) & Canonical Scene/Prefab Schemas

## 1. Why `Flecs` in `yr_ecs`
`yr::World` wraps `flecs::world` while keeping Flecs' core strengths intact:
- **Native Hierarchies**: `(flecs::ChildOf, parent)` handles scene trees, transform propagation, and cascading entity destruction without manual vector trees.
- **Native Prefab Inheritance**: `(flecs::IsA, prefab_entity)` gives instant archetype instantiation with per-instance component overrides.
- **Built-in Reflection + JSON**: Core components (`yr::Transform`, `yr::Name`, `yr::Camera`, `yr::MeshRenderer`, `yr::DirectionalLight`, `yr::PointLight`) are registered with Flecs reflection so live worlds serialize directly to/from JSON and can be inspected via **Flecs Explorer**.
- **Query DSL**: Both C++ systems and AI diagnostic tools (`scene.inspect` filters) can query entities cleanly (e.g. `Transform, MeshRenderer, !Hidden`).

## 2. Canonical Text File Formats

### Scene (`.yun.scene.json`)
Validated against `schemas/yun.scene.schema.json`.
- `version`: format semver (`"1.0"`).
- `settings`: `fixed_dt`, `seed` (deterministic RNG), `render_graph` path, `environment` lighting.
- `entities`: flat ordered array of entity descriptors with stable string `id`, optional `parent` (`ChildOf`), optional `prefab` (`IsA`), and `components` or `overrides` map.

### Prefab (`.yun.prefab.json`)
Validated against `schemas/yun.prefab.schema.json`.
- Reusable entity/sub-hierarchy template supporting nested children and typed component defaults.

### Material (`.yun.mat.json`)
Validated against `schemas/yun.mat.schema.json`.
- References a Slang shader/material model (e.g. `"pbr_standard"`, `"pbr_clearcoat"`, `"unlit"`), scalar/vector parameters, texture slots (sRGB vs Linear explicitly marked), and pipeline flags (`alpha_mode`, `double_sided`).
- **PBR 텍스처 슬롯** (`textures.<슬롯>.path`/`color_space`): `albedo`(sRGB), `normal`(linear), `metallic_roughness`(linear, G=roughness, B=metallic), `emissive`(sRGB), `occlusion`(linear, R), `detail_albedo`, `detail_normal`, `height`(linear, R, 아래 "높이 맵·시차·지형 혼합"). 지정하지 않은 슬롯은 메시(glTF)의 텍스처를 그대로 씁니다. 파일이 없거나 디코드에 실패하면 경고를 파일 버전마다 한 번 남기고 같은 폴백을 씁니다. `emissive` 텍스처를 주고 `vectors.emissive`가 없는데 계수가 0이면 1로 올립니다.
- **알파 모드** (`alpha_mode`, `alpha_cutoff`): glTF `alphaMode`와 같은 `"OPAQUE"`/`"MASK"`/`"BLEND"`(소문자도 받음)로 메시(glTF) 재질의 모드를 덮습니다. 없으면 메시의 모드를 그대로 씁니다. `OPAQUE`는 기본 색 알파를 무시(1)하고 `scalars.transparent`보다 우선합니다. `MASK`의 컷오프는 `alpha_cutoff`((0, 1]) → 메시의 컷오프 → 0.5 순입니다. `alpha_mode` 없이 `alpha_cutoff`만 주면 이미 MASK인 메시의 컷오프만 바꿉니다(OPAQUE를 MASK로 만들지 않음). 잘못된 값은 경고(`invalid_alpha_mode`·`invalid_alpha_cutoff`)하고 무시합니다.
  - 패스별 사용: 메시 G-Buffer와 CSM 그림자는 `알파 × base_color.a < 컷오프`를 버립니다(고정 컷오프). MASK는 기본 색 알파가 1보다 작아도 반투명 패스로 가지 않습니다(glTF 규약). `BLEND`(투과 없음)는 메시는 반투명 전방 패스로 가고 그림자를 드리우지 않으며, **식생**(G-Buffer·그림자 캐스터·임포스터 베이크)은 섞을 수 없어 컷오프 0.5의 커버리지 알파 테스트(TAA 알파 투 커버리지)로 그립니다. 이전에는 식생 BLEND 잎이 불투명 사각형으로 그려졌습니다.
- **UV 변환** (`uv_transform: { "offset": [u, v], "scale": [u, v], "rotation": 라디안 }`): glTF `KHR_texture_transform`과 같은 T·R·S 순서로 `TEXCOORD_0`을 변환해 모든 텍스처 슬롯(`albedo`·`normal`·`metallic_roughness`·`emissive`·`occlusion`)을 읽습니다. `detail_*` 층과 삼면 투영은 변환하지 않습니다(원래 UV·월드 좌표 기준). 로더가 glTF의 `KHR_texture_transform`을 이미 UV에 구웠다면 그 위에 한 번 더 적용됩니다. 노멀 맵의 기울기는 변환의 회전·반전을 따라 메시 탄젠트 기준으로 돌려 받습니다. 메시 G-Buffer, 그림자, 반투명, 식생 G-Buffer·그림자, 임포스터 베이크가 같은 변환을 씁니다. 0 배율이나 유한하지 않은 값은 경고(`invalid_uv_transform`)하고 무시합니다. 예: 잎 아틀라스 오른쪽 위 4분의 1을 카드에 입히기 `{"offset":[0.5,0],"scale":[0.5,0.5]}`.
- **유리 반사** (`scalars.ssr_reflection`, `scalars.env_reflection`): 반투명 전방 패스(`transmission`/`transparent` 재질)의 반사 출처를 고릅니다.
  - `ssr_reflection`(0~1, 기본 0): 화면 공간 반사(물과 같은 깊이 행진)를 그 비율만큼 환경 큐브맵 반사 위에 섞습니다. 화면 밖이나 가려진 광선은 큐브맵으로 돌아갑니다.
  - `env_reflection`(0~4, 기본 1): 큐브맵 반사의 배율이며 반사 차폐로 씁니다. 예를 들어 처마 밑 창이 열린 하늘을 그대로 비추지 않게 0.2 정도로 낮춥니다.
  - 두 값이 기본값이면 이전 이미지와 같습니다. 태양 GGX 반사점은 바꾸지 않습니다.
- **높이 맵·시차·지형 혼합** (스테이지 2.5 묶음2): 메시 재질에 `textures.height`(linear, R = 높이, 1 = 위)와 다음 `scalars`를 주면 확장 G-Buffer 셰이더(`fs_main_ext*`)로 그립니다. 아무것도 주지 않은 재질은 이전 셰이더 그대로라 비트 동일합니다(D9 회귀 FLIP 0).
  - `parallax_depth_m`(> 0이면 켬, `height` 필요), `parallax_steps`(4~64, 기본 16): 시차 가림 매핑(POM). 시선 광선을 높이장 안으로 행진해 UV를 옮깁니다. 걸음 수는 정면 4 → 비스듬히 `parallax_steps`, 마지막 두 걸음 사이를 선형 보간합니다. 모든 텍스처 슬롯이 옮긴 UV를 원래 UV의 기울기로 읽어 밉이 튀지 않습니다.
  - `pixel_depth_offset`(0/1): 시차로 들어간 깊이를 깊이 버퍼에 씁니다(PDO, `SV_Depth`). 자갈이 지형·풀과 만나는 선이 평면이 아니라 알갱이 높이로 맞물립니다. 래스터 깊이보다 앞으로 나오지는 않습니다. 비스듬한 시선에서는 깊이가 `depth / cos` 만큼 들어가므로 얇은 판 메시는 `double_sided: false`를 권합니다(뒷면이 이길 수 있음). 조기 깊이 테스트가 꺼지므로 화면을 넓게 덮는 재질에만 씁니다.
  - `height_puddles`(0/1): 아래 `SurfaceWetness`의 웅덩이가 높이 맵의 낮은 곳(자갈 틈)부터 찹니다.
  - `terrain_blend_height_m`(> 0이면 켬), `terrain_blend_depth`(기본 0.15), `terrain_blend_normal`(기본 0.7), `terrain_blend_up_bias`(기본 0.5): 바위·통나무처럼 지형에 놓인 메시 아래쪽에 지형 레이어(상위 2개 스플랫, 레이어 높이 블렌드·안티 타일링·매크로 틴트 포함)를 입힙니다. 메시 위치의 지형 높이 위 `terrain_blend_height_m` 띠 안에서 지면 몫이 접점 1 → 띠 중간 0.5 → 위 0으로 줄고, 위를 보는 면은 `up_bias × normal.y / 2`만큼 더, 아래를 보는 면은 덜 받습니다. 경계는 Height-Lerp(지면 몫 + 레이어 미세 높이 대 메시 몫 + 메시 AO)라 메시의 틈부터 흙이 스밉니다. 투영은 지형 노멀 위 Y 투영 + 옆면 X/Z 삼면 투영입니다. 지형이 없거나 레이어가 없으면 꺼집니다. 이음새가 남는 바위 밑동(스캔 바위의 다른 색 흙)을 지형과 잇는 용도입니다. glb 내장 재질 위에 스칼라만 있는 `.yun.mat.json`을 덧씌워 켤 수 있습니다.
- **occlusion**: G-Buffer albedo 알파에 담아 조명 패스에서 간접광에만 `min(GTAO, 머티리얼 AO)`로 적용합니다. 투명 forward·식생 패스는 아직 적용하지 않고, glTF `occlusionTexture`도 읽지 않습니다.
- **핫스왑**: `.yun.mat.json`을 저장하면 다음 프레임에 반영됩니다(GLB 재패킹 불필요). 같은 경로의 이미지 내용만 바꾼 것은 반영되지 않습니다(텍스처 캐시는 경로 기준). 식생은 다시 산란할 때 반영됩니다(`FoliageField`가 바뀌지 않은 채 같은 씬을 다시 불러오면 식생을 다시 만들지 않으므로, 재질 파일만 고친 것은 보이지 않습니다).

### 하늘 밝기와 노출 (`SkyAtmosphere`)
- `sky_intensity`(기본 1), `sky_tint`(기본 `[1, 1, 1]`, 선형 RGB): **보이는 하늘**의 복사 휘도 배율입니다. `settings.environment_hdri` 배경과 기본 환경 배경, 절차 하늘·동적 하늘(`dynamic_sky`)의 배경, 물에 비친 하늘(환경 반사)에 적용됩니다. 노출(`PostProcessVolume.exposure_ev`)과 별개라, 숲 바닥을 밝히려고 노출을 올릴 때 하늘이 날아가지 않게 이 값을 낮춥니다. 예: `exposure_ev +1`, `sky_intensity 0.5`이면 하늘은 그대로, 지면은 2배. 구름 합성과 대기 원근(지오메트리에 더해지는 산란)은 바꾸지 않습니다.
- `ibl_intensity`(기본 1): 이미지 기반 조명(환경 확산·반사광)의 배율입니다. 디퍼드 조명, 반투명 전방 패스, 물의 환경 산란광에 적용되며 하늘 배경은 바꾸지 않습니다. RT GI 경로의 하늘 조명에는 아직 적용하지 않습니다.
- 세 필드는 `SkyAtmosphere` 엔티티가 있을 때만 쓰입니다. 없거나 기본값이면 이전 이미지와 같습니다. 유한하지 않거나 음수인 값은 기본값/0으로 고정되고, 상한은 1000입니다.

### 시각과 태양 위치 (`SkyAtmosphere.time_of_day_h`)
- `time_of_day_h`(기본 -1 = 끔, 0~24 지방 태양시), `latitude_deg`(기본 45, -90~90), `day_of_year`(기본 172 = 하지, 1~366), `north_heading_deg`(기본 0 = 북쪽이 −Z, 동쪽이 +X; Transform 요(yaw)와 같은 회전 방향): `time_of_day_h >= 0`이면 적위(Cooper 식)·시간각으로 태양 방향을 계산해 `DirectionalLight` 엔티티의 회전 대신 씁니다. 그림자(CSM), 디퍼드 조명, 하늘(동적·절차), 안개·대기 원근, 물, 구름, 식생이 모두 이 방향을 받습니다. 강도·색은 `DirectionalLight` 값이고, `dynamic_sky`를 켜면 대기 투과율이 낮은 해를 붉게 물들입니다.
- 해 질 녘 예(위도 57°, 9월 2일 = 245일, 17.8시 → 고도 7.9°): `{"dynamic_sky": true, "cloud_enabled": true, "time_of_day_h": 17.8, "latitude_deg": 57, "day_of_year": 245, "north_heading_deg": 170}`. `north_heading_deg`로 해가 지는 방위를 장면의 원하는 쪽(예: 호수 너머)으로 돌립니다. HDRI 없이 동적 하늘(`dynamic_sky`)·구름 층(`cloud_*`)·Sky-SH IBL로 하늘·태양·환경광을 함께 만듭니다.
- 유한하지 않은 값은 기본값으로, 범위 밖은 경계로 고정합니다(24시 초과는 24). 끄면(음수) 이전과 같습니다.

### 국소 안개 (`LocalFogVolume`)
- 엔티티 하나가 국소 안개 볼륨 하나입니다. `Transform`의 로컬 단위 상자 [-0.5, 0.5]³(위치·회전·크기)를 차지하며, 용도는 계곡 안개, 물안개, 숲 바닥 안개, 굴뚝 연기입니다. `PostProcessVolume.volumetric_fog_enabled`의 froxel 안개(160×90×64)에 밀도와 산란을 더합니다. 그래서 같은 그림자(CSM·구름 그림자)와 위상 함수를 받고, 패스는 추가되지 않습니다.
- 필드:
  - `shape`(`"box"`/`"ellipsoid"`)
  - `density`(1/m)
  - `albedo`(선형 RGB 산란 색)
  - `height_falloff`(볼륨 바닥에서 위로 `exp(-h × falloff)`)
  - `edge_softness`(0~1, 가장자리 페이드 폭)
  - `noise_strength`·`noise_scale_m`: 값 노이즈 2옥타브의 가닥
  - `wind_mps`: 노이즈가 흐르는 속도(m/s)
  - `visible`
- 카메라에 가까운 순으로 보이는 볼륨 10개까지만 그립니다(`render::kMaxLocalFogVolumes`). `fog_max_distance` 너머, 밀도 0, 크기 0인 볼륨은 뺍니다.
- 주변광: 국소 볼륨은 하늘 주변광을 `sun_intensity`에 비례해 받습니다(대기 LUT의 하늘 복사가 `sun_intensity` 단위이므로). 그래서 그늘 속 연기가 어두운 얼룩이 되지 않습니다. 전역 높이 안개는 이전의 고정 주변광을 그대로 씁니다.
- **하늘빛 안개** (`PostProcessVolume.fog_sky_ambient`, 0~16, 기본 0 = 끔): 0보다 크면 froxel 안개(전역 높이 안개와 국소 볼륨 모두)의 주변광을 동적 하늘의 Sky-SH(L2, 9계수, IBL이 이미 만드는 버퍼)에서 읽고 이 값을 곱합니다. 하늘 SH를 위상 함수로 접어(Funk–Hecke, 차수 l에 `g^l`, `g` = `fog_anisotropy`) 시선 방향으로 평가하므로, 노을 쪽을 볼 때는 분홍·금빛, 반대쪽은 푸른 하늘빛을 받고 밝기도 하늘 밝기를 따라갑니다. 위 고정 주변광(`1/4π` 상수)은 실제 하늘 복사보다 한 자릿수 이상 어두워, 그늘 쪽 산기슭 안개가 원경 공기원근보다 밝게 서지 못했습니다(경로 D5 "계곡 안개"). 대기(`settings.atmosphere`)와 `SkyAtmosphere.dynamic_sky`가 켜져 있어야 하며, 없으면 이전 주변광을 씁니다(빈 SH 대체 버퍼를 묶음). 켜면 같은 밀도의 안개가 밝아지므로 장면의 안개 밀도를 다시 맞춥니다(경로 D8: 전역 0.0004, 물안개 0.003). 비용: froxel당 SH 평가 1회(1080p 안개 주입 약 +0.04 ms).
- **매끈한 froxel 복원** (`PostProcessVolume.fog_smooth_froxels`, 기본 `false`): 안개 적용 패스가 froxel 볼륨(화면 160×90)을 화면 xy에서 3차 B-스플라인으로 복원합니다(Sigg·Hadwiger 방식의 삼선형 탭 4개, 깊이 축은 선형). 기본 삼선형은 1080p에서 12 px 크기 froxel 경계가 엷은 안개 가장자리에 계단으로 보입니다. B-스플라인은 저역 통과라 볼륨 안쪽 밝기는 그대로이고 가장자리만 부드러워집니다. 프레임마다 froxel 위치를 흔드는 방법은 TAA 이웃 클램프가 수렴을 막아 쓰지 않았습니다. 비용: 적용 패스 텍스처 탭 1 → 4(1080p 약 +0.04 ms).
- **GTAO 거리 페이드** (`PostProcessVolume.gtao_min_radius_px`, 기본 0 = 끔, 3단계 S3): 월드 반지름 `gtao_radius`가 화면에서 이 픽셀 수보다 작게 투영되는 먼 곳에서 AO를 줄여, 그 1/3 크기 아래에서는 AO를 끕니다. 기존 GTAO는 반지름을 최소 3 px로 고정해 탐색하므로, 1 px가 1 m를 넘는 먼 비탈에서는 표본이 반지름보다 훨씬 먼 이웃 표면에 닿아 비탈 결을 따라 세로 줄무늬 그늘을 만듭니다(3단계 해안·계곡·초원의 먼 산에서 확인, GTAO를 끄면 사라짐). 0이면 셰이더가 이전 식을 그대로 써서 이전과 비트 동일합니다. 3단계 장면은 3을 씁니다.
- 예(굴뚝 연기): `{"Transform":{"position":[9.35,6.6,2.4],"rotation_euler_deg":[-72,0,0],"scale":[1.6,7.5,1.6]},"LocalFogVolume":{"shape":"ellipsoid","density":1.6,"albedo":[0.8,0.72,0.62],"height_falloff":0.05,"noise_strength":0.8,"noise_scale_m":1.1,"wind_mps":[0.1,0.4,-0.9]}}`

### 불투명 재질 반사 차폐 (`PostProcessVolume.ssr_sky_occlusion`)
- 0~1, 기본 0(끔). 디퍼드 조명의 IBL 스페큘러(하늘 prefilter)를 화면 공간 반사 광선으로 차폐합니다. 반사 방향 R로 깊이 버퍼를 16단계(가까운 쪽이 촘촘한 2차 분포, 길이 `min(60 m, 8 m + 1.5 × 시선 깊이)`) 행진해 가리는 픽셀을 찾으면, 하늘 대신 그 픽셀의 알베도 × 주변광을 그 비율만큼 섞습니다. 화면 밖·카메라 뒤로 나가는 광선은 하늘을 유지하고, 화면 가장자리 8% 안에서 페이드합니다.
- 용도: 숲속 오두막 지붕·자갈처럼 머리 위가 수관으로 막힌 매끈한 면이 노을 하늘을 흰 거울처럼 비추던 문제(경로 D5 "지붕 윗면 흰 반사"). 재질마다 `env_reflection`을 낮추는 대신 화면의 실제 가리개를 씁니다.
- 대상: 러프니스 0.85 미만(0.55~0.85에서 페이드), 반투과 잎(G-Buffer `rm.a` < 0.99)은 제외, 스페큘러 몫(`F·specular_ao`)이 작은 픽셀은 건너뜁니다. 따라서 대상 픽셀만 광선을 쏩니다.
- 비용: 경로 D8 1080p 디퍼드 조명 +0.03~0.04 ms(대상 픽셀만 광선을 쏨). 0이면 출력이 이전과 비트 단위로 같습니다.

### 잎 투과 (`PostProcessVolume.foliage_transmission`, 스테이지 2.5 묶음4)
- 0~1, 기본 0(끔). 반투과 잎(G-Buffer `rm.a` < 1, 재질 `translucency` × 두께)의 역광 투과를 두 가지로 보강합니다. (1) 해·점광 투과 색을 알베도 대신 알베도²/휘도 쪽(엽록소처럼 투과가 더 채도 높은 노랑 연두)으로 이 비율만큼 옮깁니다. (2) 잎 뒤쪽 하늘빛(뒷면 법선 −N의 조도)을 `translucency × 값` 만큼 더합니다(확산 AO·하늘 가시도 곱). 그늘진 수관 아래 잎이 하늘을 등지고 비쳐 보입니다.
- 값이 클수록 그늘진 잎이 밝아지고 평평해집니다. 경로 D12는 0.4(출하 시점 평균 밝기 +4.5%, 그늘 5% 분위 +12%). 비용은 디퍼드 조명 +0.02 ms 안팎(측정 잡음 수준)입니다. 0이면 이전과 비트 동일합니다.

### 2026 조명: 프로브 GI · 다중 광원 (`PostProcessVolume.probe_gi_*`, `many_lights_*`, 항목 174)
둘 다 기본 꺼짐이고, 꺼져 있으면 `RtLightingPipeline`을 만들지도 기록하지도 않아 이전과 같은 이미지입니다(경로 D12 기준 실행 간 잡음 수준인 1 LSB 차이만). 레이 쿼리와 RT 메시(`RtGiPipeline` 가속 구조)가 필요하며, 없으면 경고 후 이전 조명을 씁니다. 기록: `docs/experiments/lighting_2026/LOG.md`.
- **프로브 GI** (`probe_gi_enabled`, `probe_gi_spacing_m` 기본 2, `probe_gi_intensity` 기본 1, `probe_gi_rays` 32~128 기본 64): DDGI(Majercik 2019) 방식. 카메라 중심 스크롤 프로브 격자 16×8×16을 3캐스케이드(간격 ×4)로 두고, 프로브마다 광선(TLAS 메시 + 지형 높이장)으로 팔면체 조도(6×6)와 거리 모멘트(14×14)를 갱신합니다(히스테리시스 0.95, 2프레임에 한 번씩 절반). Chebyshev 가시성으로 벽 너머 빛 샘을 막고, 프로브는 셀 중심에 두며 벽·바닥 안이나 너무 가까운 프로브는 최대 0.45 간격까지 옮깁니다(Majercik 2021). 결과는 반해상도로 샘플해 깊이·노멀 인지 업샘플 후 디퍼드 조명의 IBL 확산 조도를 대신하고(커버리지만큼), IBL 스페큘러도 같은 비율로 가립니다. 굽기 없음.
- `probe_gi_method` (기본 0): 1이면 비교용 표면 해시 캐시(월드 공간 표면 셀, 4×4 픽셀당 광선 1개)를 씁니다. 싸지만(0.2 ms) 화면에 직접 쓰기에는 얼룩 잡음이 커서 기본값으로 쓰지 않습니다.
- **다중 광원** (`many_lights_enabled`, `many_lights_candidates` 1~32 기본 8, `many_lights_reuse` 기본 true): 모든 `PointLight`를 ReSTIR DI(Bitterli 2020)로 그립니다. 16×16 타일 광원 목록에서 RIS 후보를 뽑고, 시간·공간 저장소 재사용 후 픽셀당 그림자 광선 1개(TLAS + 지형), 시간 누적 + 5×5 À-Trous 2회(반해상도) 뒤 알베도를 다시 곱합니다. 켜면 디퍼드의 그림자 없는 점광 루프를 건너뜁니다. 광원 수와 무관한 고정 비용(1080p 약 1.1 ms)입니다. `many_lights_reuse: false`는 재사용 없는 RIS(비교용, 잡음 큼)입니다.
- **점광 확장** (`PointLight.source_radius` m 기본 0, `flicker` 0~1 기본 0): `source_radius`는 ReSTIR 그림자 광선이 겨누는 발광 구 반지름(부드러운 그림자)입니다. `flicker`는 횃불·화로처럼 밝기를 사인 3개 합으로 흔듭니다(엔티티마다 위상 다름, 0이면 이전과 같음).

### 2026 사운드: 비동기 파이프라인 · 음향 · 바이노럴 · 절차적 소리 (`AudioListener.*`, `proc:` 클립, 항목 175)
세 옵션 모두 기본 꺼짐이고, 꺼져 있으면 이전과 같은 동기 경로·같은 믹스입니다(기존 `[audio]` 테스트 그대로 통과). 기록: `docs/experiments/audio_2026/LOG.md`.
- **`AudioListener.async_pipeline`**: 게임 스레드 `AudioEngine::update()`는 ECS를 한 번 훑어 프레임 스냅샷(`FrameInput`)만 만들고, 단일 생산자·단일 소비자 링(스냅샷 풀 4개)으로 전용 오디오 스레드에 넘깁니다. 보이스 생성·경로 탐색·잔향 갱신은 오디오 스레드가 합니다. 링이 차면 다음 스냅샷에 합칩니다(지속 변경은 보존). `play_clip` 등 공개 API는 즉시 지연 핸들(상위 비트 1)을 돌려주고 명령으로 넘깁니다. 들리지 않는 루프 음원(`max_distance` 밖, ×1.1 이력)은 보이스 없이 가상으로 두었다가 가까워지면 루프 위상을 맞춰 만듭니다(지연 등록). 물리 차폐 질의(`set_occlusion_query`)는 비동기에서도 호출 스레드(게임 스레드)에서 프레임당 8개까지 돕니다. `render_pcm`·`stats()`는 먼저 `flush()`로 오디오 스레드를 따라잡습니다.
- **`AudioListener.acoustics`** (`acoustic_rays` 4~64 기본 16): 정적 박스 `Collider`(트리거·동적 `RigidBody` 제외)로 삼각형 BVH를 만들고(30프레임마다 해시 검사), 청취자에서 피보나치 구면 광선을 프레임마다 회전시켜 256개를 누적합니다. 그 통계로 방 부피·표면적·흡음률을 추정해 Eyring RT60과 둘러싸임 정도를 얻고, 구역 잔향(`ReverbZone`)이 덮지 않은 몫을 기하 잔향으로 채웁니다(젖음 = 0.5 × 둘러싸임^1.5, 고역 감쇠 = 흡음률). 6축 방향 초기 반사 탭(지연 = 경로/343 m/s)을 버스에 더합니다. 음원마다 0.1 s 간격(프레임당 16개)으로 직접 경로를 검사하고, 막히면 투과(박스당 -30 dB, 막은 박스 수에 따라 저역 통과; 박스 흡음률·투과는 `Collider.acoustic_absorption`·`acoustic_transmission_db`, 기본 0.1·-30 dB; 메시·지형은 아래 Phase B1 절) 대 가장자리 회절(1·2 가장자리, Maekawa 250 Hz 이득 + 6 dB 더 깊어지는 주파수 저역 통과) 중 큰 쪽을 골라 겉보기 위치를 회절 가장자리 쪽으로 옮깁니다. 켜면 단순 물리 광선 차폐(`AudioSource.occlusion`)를 대신합니다.
- **`AudioListener.binaural`**: 스테레오 출력에서 공간 음원마다 Brown-Duda(1998) 구조적 HRTF 노드(귀별 ITD, 머리 그림자 1극 1영점 필터, 귓바퀴 에코 5개)를 둡니다. 보이스는 모노로 공간화(거리 감쇠·도플러만, 패닝 없음)된 뒤 HRTF가 방향을 맡습니다. 머리 반지름 0.0875 m, 최대 ITD 약 625 µs.
- **`proc:` 클립** (`AudioSource.clip`, `AmbientLayer.clip`, 원샷): `proc:<preset>?k=v&gain=&seed=`. WAV 없이 64프레임 블록 DSP 그래프(잡음·SVF 필터·포락선·트리거)로 만듭니다. 형식은 재생 시점에 정해집니다(공간 음원 모노, 침대 엔진 채널). 프리셋과 ECS 구동(클립에 적은 파라미터는 고정, 적지 않은 파라미터만 같은 장면·엔티티의 컴포넌트가 매 프레임 구동): `wind`(`WindSettings.strength`, `gust_strength`), `leaves`(`WindSettings.strength`), `waves`(음원에 맞는 `WaterSurface`의 `wind_speed_mps`, `wave_height_m`, `wave_length_m`, `whitecaps_from_wind`; 고르는 규칙은 Phase B1 절), `rain`(`SurfaceWetness.rain_intensity`, `wetness`, `puddle_coverage`), `waterfall`(같은 엔티티의 `Waterfall.lip_speed_mps`, 경로 낙차, `width_m`; `enabled: false`면 무음), `footsteps`(같은 엔티티의 `CharacterState.velocity` 또는 `Transform` 이동량으로 보폭마다 발걸음, `hardness`는 표면 재질: 풀 0.2, 흙 0.45, 자갈 0.6, 나무 0.7, 돌 0.9. 지형 위에서는 `TerrainLayer.footstep_hardness`가 구동). 목록·범위는 MCP `audio.list_procedural_presets`.
- 예: `"AudioListener": { "active": true, "async_pipeline": true, "acoustics": true, "binaural": true, "acoustic_rays": 16 }`, `"AudioSource": { "clip": "proc:waterfall?width=6", "looping": true, "max_distance": 60 }`.

### 버스 믹서와 SoundCue (`AudioListener.mixer`, `cue:` 클립, Phase G3-b)
기본 꺼짐이고, 끄면 이전 경로 그대로입니다. 예제: `samples/audio/sound_cues.yun.scene.json`.
- **`AudioListener.mixer`**: 128프레임 블록 믹서를 켭니다. 버스는 Master·BGM·SFX·Voice·Ambient. `cue:` 클립을 처음 쓰면 저절로 켜집니다. 렌더 콜백에는 할당·뮤텍스·파일 읽기·JSON 해석이 없습니다(명령은 SPSC 링, 보이스는 미리 할당, 레시피는 불변 구조체의 원자적 포인터 교체).
- **`cue:<경로>.cue.json[?param=값&switch=단어]`** (`AudioSource.clip`, 원샷, 스크립트): `wave`·`layer`·`random`(가중치, `no_repeat`)·`switch`(재질·상태)·`blend`(RTPC 크로스페이드)·`sequence`(지연 사슬) 노드의 재귀 트리입니다. `wave`에는 `lufs`(정규화 목표)와 `envelope_ms: [어택, 홀드, -60 dB까지 감쇠]`(로딩 때 PCM에 구움)를 줄 수 있습니다. 노드마다 `volume_jitter_db`, `pitch_jitter_st`, `jitter_ms`(샘플 단위 지연)를 줄 수 있고, `role: "sub"`가 있으면 `core`·`tail` 층에 80~120 Hz HPF가 걸립니다. 큐마다 `group`(동시 보이스 수·쿨다운), `priority`, `max_distance`가 있습니다. `wave.clip`은 WAV 파일이나 `tone:`·`proc:`·`sfx2:`·`modal:`·`formant:`·`sfxcore:<이름>|<대체 클립>`입니다(뒤의 넷은 `YR_ENABLE_AUDIO_GEN` 빌드).
- **`AudioListener.steam_audio`, `steam_reverb`** (`YR_ENABLE_STEAM_AUDIO` 빌드, 믹서 필요): 측정 HRTF와 방 잔향. `steam_reverb`는 `"trace"`(워커 스레드에서 실시간 추적) 또는 `audio.bake_reverb`가 쓴 파일입니다. 켜면 `ReverbZone`·기하 잔향을 대신합니다. 차폐·회절은 기존 BVH 결과를 그대로 씁니다. 빌드에 없으면 경고 한 번 뒤 내장 모델로 재생합니다.

### JejuOlle 통합 요청 반영 (Phase B1, 항목 179: ECR-G14~G18·A01~A03·R01)
새 필드는 모두 기본값이 이전 동작과 같습니다(렌더링 기본 장면은 비트 동일). 기록: `docs/experiments/phase_b1/LOG.md`.
- **프로브 GI 그늘 톤** (`PostProcessVolume.probe_gi_ground_bounce` 기본 1, 0~4; `probe_gi_tint` 기본 [1,1,1], 0~4; `probe_gi_ibl_mix` 기본 0, 0~1): 지면 바운스는 프로브 광선이 지형에 맞았을 때 지형 알베도에 곱합니다(모래 바닥의 따뜻한 반사광). 틴트는 프로브 조도에 곱하는 색이고, `ibl_mix`는 프로브 가중치를 줄여 그만큼 HDRI·하늘 환경광(IBL)을 남깁니다(`irradiance = lerp(ibl, probe·tint, gi_weight·(1 − ibl_mix))`).
- **glTF 부분 재질** (`MeshRenderer.part_materials`): `FoliageSpecies.part_materials`와 같은 규칙(`part` = glTF 재질 이름·메시 이름·`#<부분 번호>`, 앞 16개, 목록 순서대로 `material` 위에 적용)으로 glTF에 구운 재질 일부에만 `.yun.mat.json`을 덧씌웁니다. 그래서 `interior_*`·`terrain_blend_*`·`parallax_*` 같은 재질 키를 창·바위 재질 이름 하나로 걸 수 있습니다(창마다 별도 엔티티 불필요). 아무 부분과도 맞지 않는 항목은 메시·항목별로 한 번 경고합니다.
- **암벽 디테일 거리·면적 페이드** (`PostProcessVolume.rock_detail_fade_distance_m` 기본 0 = 끔, `rock_detail_patchiness` 0~1 기본 0): `rock_detail` 층리를 카메라 거리 `fade`~2×`fade` 구간에서 지우고, 약 15~40 m 크기 저주파 잡음으로 일부 면적만 남깁니다(`patchiness` 1이면 대략 절반). 큰 화구벽 전체를 덮어 등고선 띠처럼 보이던 문제(ECR-G16)를 줄입니다.
- **절차 데칼 얼룩색** (`Decal.stain_color` 선형 알베도 기본 [0.6, 0.58, 0.52], `Decal.stain_mix` 0~1 기본 0): 절차 종류(균열·물 얼룩·이끼·때)의 패턴 알베도를 이 색 쪽으로 섞습니다. 거의 검은 곱셈 어둡힘이라 어두운 현무암에서 안 보이던 얼룩을 밝은 백화(소금·석회)나 녹물색으로 만들 수 있습니다.
- **음향 메시** (`Collider.acoustic_absorption` 기본 0.1, `Collider.acoustic_transmission_db` 기본 -30): `AudioListener.acoustics`가 켜져 있으면 런타임이 정적 `mesh`/`convex` 콜라이더(MeshRenderer 충돌 모델)와 `generate_collider` 지형 높이장(한 변 256칸 이하로 줄임, 흡음 0.3·투과 -60 dB)을 월드 공간 삼각형으로 모아 박스 콜라이더와 같은 BVH에 넣습니다(60프레임마다 서명 검사, 합계 40만 삼각형 상한). 메시의 수평에 가까운 면을 위에서 맞힌 광선은 '지면'으로 쳐서 반사(부피 추정)에는 쓰되 둘러싸임에는 넣지 않습니다. 그래서 열린 지형은 잔향 없는 자유 음장으로 남습니다. 메시·지형이 막으면 경로를 따라 24점에서 위쪽 표면 높이를 재고, 가장 높은 능선(과 떨어진 두 번째 능선)을 경로를 가로지르는 수평 가장자리로 써 1·2가장자리 회절을 계산합니다. 박스는 이전처럼 상자 가장자리를 씁니다.
- **발걸음 지형 재질** (`TerrainLayer.footstep_hardness` 0~1, 기본 -1 = 설정 안 함): 지형 레이어에 경도를 주면 `proc:footsteps` 음원 위치의 스플랫 가중 평균(경사가 `cliff_slope_threshold`보다 가파르면 `cliff_layer`)으로 `hardness`를 매 프레임 구동합니다. 어느 레이어도 설정하지 않으면 클립 값 그대로입니다.
- **파도 소리 수체 선택**: `proc:waves`는 같은 엔티티의 `WaterSurface`, 없으면 음원에서 가장자리까지 30 m 이내의 가장 가까운 유한 수체(호수·웅덩이), 없으면 첫 무한 바다, 없으면 가장 가까운 유한 수체를 읽습니다. 이전에는 엔티티 순서상 첫 수체를 모두가 읽어서, 화구호가 해안 파도를 구동할 수 있었습니다.
- **소크 계측** (환경 변수 `YR_RESOURCE_LOG_FRAMES=N`, 기본 끔): N프레임마다 `[soak]` 정보 로그로 살아 있는 RHI 텍스처·버퍼·파이프라인·가속 구조 수, 바인딩 셋 캐시 크기, 프로세스 VRAM 사용량·예산(VK_EXT_memory_budget)을 남깁니다. `render.profile_frame` 보고서에도 `vram_usage_mb`·`vram_budget_mb`·`rhi_live_*`가 같은 값으로 들어갑니다(`vram_used_mb`는 이전처럼 어댑터 VRAM 총량).

### 저비용 실사 마감 (`PostProcessVolume.surface_detail` 등, `Decal.kind`, `LightShaft`, 재질 `interior_*`, 항목 176)
모두 기본 꺼짐입니다. 0이면 셰이더가 이전 경로를 그대로 타서 이전과 비트 동일합니다(기록: `docs/experiments/detail_tricks_2026/LOG.md`). 사실적 룩 프리셋(`studio_pbr` 제외 7종)과 `stage3/biome_looks.json`은 `rock_detail 1`, `film_grain 0.2`, `chromatic_aberration 0.002`를 함께 켭니다. 그래서 AI가 룩을 고르면 같이 적용됩니다. `surface_detail`은 스캔·텍스처 에셋에서 보이는 이득이 G-버퍼 비용(경로 D +0.15 ms)보다 작아 직접 켜는 옵션으로 남겼습니다.
- **표면 마감** (`PostProcessVolume.surface_detail` 0~1): G-버퍼에서 모든 메시 재질에 월드 공간 절차 레이어를 얹습니다(`shaders/pbr/surface_detail.slang`). 내용은 매크로 밝기·색조 변화(4 m·1.1 m 두 옥타브), 미세 노멀(3 cm, 화면 발자국으로 페이드), 매끈한 면의 지문·얼룩과 가까이서만 보이는 스크래치(화면 발자국 1 cm 이하), 위를 향한 면의 먼지 러프니스입니다. 재질 스칼라 `surface_detail`(기본 1)은 이 값의 몫이며, 0이면 그 재질만 빠집니다(유리·UI 판 등).
- **지형 암벽 디테일** (`rock_detail` 0~1, `rock_detail_scale` 기본 1): 지형의 가파른 면(`cliff_slope_threshold` 이상)에 월드 공간 층리를 얹습니다. 층리는 1.5 m 두께로 휘어진 띠, 띠마다 다른 톤, 띠 아래 어두운 이음과 처마 노멀입니다. 그 위에 띠마다 엇갈리는 수직 절리, 블록별 풍화 톤, 이음 아래 빗물 줄무늬를 더합니다. 하이트맵 침식만으로는 나오지 않는 층리·절리를 만들고 절벽 UV 늘어짐을 가립니다. Voronoi 균열망은 도자기 빙렬처럼 보여 버렸습니다.
- **필름 그레인** (`film_grain` 0~1): 톤맵·LUT 뒤 중간톤 위주 휘도 잡음(진폭 0.09×값, 프레임마다 바뀜, 평균 0)입니다. 약한 색수차는 기존 `chromatic_aberration`(가장자리 UV 오프셋 = 값×0.5, 0.002 ≈ 1080p 모서리 2 px)을, 비네팅은 `vignette_intensity`를 씁니다.
- **절차 데칼** (`Decal.kind`: `crack`·`water_stain`·`moss`·`grime`, `pattern_scale_m` 기본 1, `seed`, `uv_rect`): 텍스처 없이 데칼 상자 평면에서 패턴을 계산합니다. 균열은 Voronoi 가지 선 + 범프, 물 얼룩은 위쪽 젖은 띠에서 흘러내린 줄, 이끼는 뭉치 + 솜털 범프(위를 향한 면에 모임), 때는 아래로 짙어지는 얼룩입니다. 어둡게 하는 종류(균열·얼룩·때)는 거의 검은 색을 알파로 섞어 `dst × (1 − a)` 곱셈 어둡힘이 되므로 바탕 텍스처가 살아 있습니다. 텍스처가 있으면 패턴에 곱합니다. `uv_rect`(u0, v0, u1, v1)는 트림 시트의 한 칸을 상자에 맞춥니다. 배치는 MCP `scene.add_decals`(05 문서)를 씁니다.
- **갓레이 카드** (`LightShaft`: `color`, `intensity`, `phase_g` 0.6, `softness`, `noise_strength`, `near_fade_m`, `align_to_sun`, `seed`, `visible`): 엔티티의 단위 상자 안을 지나는 햇빛 기둥입니다. 빛은 로컬 −Y로 진행하고, `align_to_sun`이면 위치·크기는 두고 축을 해 방향에 맞춥니다. 장면 깊이로 잘린 8걸음 해석적 적분에 HG 위상, 줄무늬·먼지 잡음을 쓰며, `hdr_lit`에 가산합니다(RDG 패스 `light_shafts`, TAA 앞). 밝기는 해(`DirectionalLight` 색 × 조도/30000) × 0.06/m × `intensity`라 밤에는 꺼집니다. 볼류메트릭 안개가 필요 없습니다. 엔티티가 없으면 패스도 없습니다.
- **다중 인테리어 매핑** (재질 `interior_depth` > 0, `interior_room_size`(창 칸 너비·높이, UV), `interior_room_offset`(칸 모서리 UV), `interior_seed`, `interior_light`(램프 복사, 0 = 꺼짐), `interior_light_color`, `interior_curtains` 0~1, `interior_brightness` 기본 0.6): 창유리 재질이 방 지오메트리 없이 뒤에 가구 있는 방을 보여 줍니다(`shaders/pbr/interior_mapping.slang`). UV 한 칸이 창 하나이고, 방은 칸의 2.6배 너비·높이에 깊이 `interior_depth`이며 창은 앞벽 가운데에 있습니다. 시선 광선을 방 상자에서 추적해 바닥(판재·러그)·천장·통나무 벽·뒷벽(액자·선반)·가구 상자·탁자·커튼(유리 바로 뒤, 창 양옆)을 찾습니다. 결과는 알베도로 내보내 장면 해·하늘이 비추고 유리 반사는 그대로 둡니다. 램프는 발광입니다. 방의 축은 보간된 메시 탄젠트에서 얻고, 부호만 화면 미분으로 구한 dP/du·dP/dv(화면 손잡이 보정 포함)에 맞춥니다. 그래서 메시 탄젠트 규약과 무관합니다. 법선은 기하 법선을 씁니다(노멀 맵·표면 마감 미세 노멀로 방이 일렁이지 않게). 칸마다 시드가 달라 방이 다릅니다.

### 폭포 (`Waterfall`, 스테이지 2.5 묶음3)
경로를 따라 떨어지는 물줄기 한 장(시트)입니다. 엔티티마다 하나, 최대 8개(`render::kMaxWaterfalls`)를 그립니다. 컴포넌트가 없거나 `enabled: false`면 패스도 PSO도 만들지 않아 이전과 비트 동일합니다.
- **모양** (`path`, `width_m`, `spread`, `bulge_m`): `path`는 엔티티 로컬 점 목록(2개 이상, 첫 점이 위)입니다. 로컬 +X가 물줄기 가로, 볼록함(`bulge_m`)은 로컬 +Z 쪽입니다. CPU가 Catmull-Rom으로 48줄을 같은 호 길이로 다시 뽑고, 폭은 위 `width_m`에서 아래 `width_m × spread`로 넓어집니다. 단면은 가운데가 `bulge_m`만큼 볼록한 활 모양입니다.
- **흐름(Flowmap)**: Valve(Vlachos 2010)식 2위상 교차 블렌딩. 위상 두 개가 반 주기(`flow_cycle_s`) 어긋나 삼각 가중으로 섞여 위상이 돌아가는 순간이 보이지 않습니다. 섞인 구간의 대비는 분산 보존 정규화로 지킵니다. 가로로 천천히 휘는 흐름장(사행)을 위에 얹습니다.
- **중력 가속 스트레치** (`lip_speed_mps`, `stretch`): 줄마다 속력 v = √(v0² + 2g·낙차)이고, 무늬 좌표는 이동 시간(∫ v0/v ds)이라 아래로 갈수록 줄무늬가 v/v0배 길어집니다. `stretch` 0이면 늘이지 않고, 1이면 물리 그대로입니다. 줄무늬 크기는 `streak_scale_m`입니다.
- **포말** (`foam`, `foam_depth_m`, `pool_foam_radius_m`): 떨어질수록 공기가 섞여 하얘집니다(1 − e^(−낙차/1.2 m)). 장면 깊이와 가까운 곳(`foam_depth_m` 안, 바위·물 바닥)은 Depth Fade 접촉 포말이 됩니다. `pool_foam_radius_m` > 0이면 낙하 지점 수면에 같은 2위상 흐름을 방사형으로 쓰는 포말 원판을 깝니다.
- **조명**: 얇은 물은 프레넬 하늘 반사 + 태양 하이라이트 + `water_color` 투과광, 포말은 앞뒤에서 받는 산란광(감싸기 + 역광 투과)입니다. 태양 그림자는 같은 프레임 CSM을 4탭 PCF로 받습니다.
- **그리기**: 반투명 패스에서 수면 다음에 그립니다(정점 버퍼 없음, 줄은 스토리지 버퍼). 깊이 버퍼는 쓰지 않고, 장면 깊이(수면 포함)를 직접 읽어 뒤에 있으면 버리고 교차선은 8 cm 동안 부드럽게 녹입니다. 사전 곱 알파 블렌딩. PSO는 처음 그릴 때 컴파일합니다.
- **물보라**: 엔진에 따로 두지 않고, 낙하 지점에 `VfxEffect` 레시피(2D 유체 플립북 `smoke` 카드 + `spray` 물방울)를 둡니다. 예: `docs/experiments/prompt_to_scene/scene_d/vfx/waterfall_mist.yun.vfx.json`.
- 예: `"Waterfall": { "path": [[0, 0.18, -0.9], [0, 0.06, -0.15], [0, -1.34, 0.94], [0, -3.72, 1.57]], "width_m": 2.4, "spread": 1.5, "lip_speed_mps": 1.8, "streak_scale_m": 0.3, "pool_foam_radius_m": 2.8 }`.
- 런타임 `update_waterfall_render()`가 매 프레임 월드 변환을 적용해 `PbrPipeline::set_waterfalls`로 넘깁니다. 비용(경로 D11, 1080p): `LOG_D11.md` 참고.

### 비 젖음·웅덩이 (`SurfaceWetness`, 스테이지 2.5 묶음2)
장면에 하나 두는 전역 컴포넌트입니다(첫 `enabled` 엔티티만 씀). 지형 G-Buffer와 메시 G-Buffer가 같은 함수(`shaders/pbr/surface_wetness.slang`)로 적용합니다. 컴포넌트가 없거나 `enabled: false`면 셰이더가 곧바로 돌아가 이전과 비트 동일합니다. 식생·풀·반투명 패스는 적용하지 않습니다.
- **다공성 암화** (`wetness` 0~1, 기본 0.5): 거친 비금속(러프니스 0.3 위)일수록 다공성으로 보고 알베도를 최대 0.42배까지 어둡게, 채도는 최대 1.35배로 올립니다. 물막은 `wetness²`로 러프니스를 0.12 쪽으로 내립니다(축축한 땅은 무광). 위를 보는 면이 1, 벽이 0.5, 아래를 보는 면이 0의 비를 받습니다. 금속은 물막만 받습니다.
- **웅덩이** (`puddle_coverage` 0~1, `puddle_scale_m`, `hollow_radius_m`·`hollow_depth_m`, `puddle_roughness` 기본 0.05, `puddle_min_normal_y` 기본 0.92): 채움 신호(지형: 하이트맵 오목함 + 패치 노이즈 + 레이어 미세 높이, 메시: `height_puddles` 재질의 높이 맵 + 패치 노이즈)가 수위(`coverage` 0 = 없음, 1 = 평지 전부)를 넘는 평지에 물을 채웁니다. 물속은 노멀을 위로 평탄화하고 러프니스를 `puddle_roughness`로, 알베도를 0.75배로 낮춥니다. 둘레 0.1 띠는 물이 없어도 흠뻑 젖습니다. 반사는 디퍼드 IBL + `PostProcessVolume.ssr_sky_occlusion` 화면 공간 하늘 차폐가 맡습니다(별도 반사 패스 없음).
- **빗방울 파문** (`rain_intensity` 0~1, `ripple_size_m` 기본 0.35, `ripple_strength` 기본 0.25): 웅덩이 위에 어긋난 칸 격자 3겹, 칸마다 무작위 중심·위상으로 퍼지는 고리(한 파장 묶음)의 해석적 노멀 기울기를 더합니다. 시간은 시뮬레이션 시각입니다. 고리 띠가 2픽셀 가까이 작아지는 거리에서 사라집니다(먼 웅덩이 반짝임 방지).
- 런타임 `update_wetness_render()`가 매 프레임 `PbrPipeline::set_surface_wetness`로 넘깁니다. 비용(경로 D10, 1080p): 지형 G-Buffer +0.09~0.12 ms.

### 동적 날씨 (`Weather`, 항목 181)
장면에 하나 두는 전역 컴포넌트입니다(첫 `enabled` 엔티티만 씀). 목표 `state`(`clear`/`fog`/`rain`/`wind`/`storm`) × `intensity`(0~1) 한 값으로 기존 자산을 함께 움직입니다. 컴포넌트가 없거나, 맑음으로 가라앉았거나(가중치가 모두 0), `enabled: false`면 모든 소비자가 저작 값을 그대로 써서 이전과 비트 동일합니다.
- **필드**: `state`(기본 `"clear"`), `intensity`(1), `transition_s`(20, 시뮬레이션 초, 0 = 즉시), `particles`(true), `particle_density`(1), `enabled`(true), 그리고 실시간 가중치 `fog`·`rain`·`wind`·`wetness`(0~1). 가중치는 장면 파일에 같이 저장되므로 비 오는 중에 저장한 장면은 비 오는 상태로 열립니다.
- **전환**: 매 시뮬레이션 스텝(`advance_weather`, `fixed_dt`)마다 `fog`·`rain`·`wind`가 목표로 `dt / transition_s`씩 선형으로 다가갑니다. 목표: `fog` = (k, 0, 0), `rain` = (0, k, 0.2k), `wind` = (0, 0, k), `storm` = (0, k, 0.85k), `clear` = 0(k = `intensity`). 땅 젖음 `wetness`는 늦게 따라갑니다. 비가 오면 30 s, 그치면 120 s 비율로 `rain`을 쫓으므로 비가 그쳐도 한동안 젖어 있습니다.
- **소비자(프레임마다 복사본에 적용, 저작 컴포넌트는 바꾸지 않음)**:
  - 하늘·해(`SkyAtmosphere`): 구름 덮임(o = max(rain, 0.8·fog) + 0.3·wind·(1−rain))으로 `cloud_coverage` → 0.97, 비·안개로 `cloud_type` → 층운 0.08, `cloud_density` ×(1 + 1.5·rain + 0.5·fog), 구름 바람 ×(1 + 2·wind), `mie_scattering` ×(1 + 8·fog + rain), `sky_intensity` ×(1 − 0.35·rain)(1 − 0.15·fog), 하늘 `sun_intensity` ×(1 − 0.6·rain)(1 − 0.35·fog)(구름이 대기의 해도 가림: 비 오는 노을이 금빛이 되지 않음). 구름 주변광은 max(rain, fog)만큼 천정의 파란색에서 회색 다중 산란광(하늘 휘도 + 0.05 × 해 복사 × sin 고도)으로 바뀝니다(`PostFxSettings::cloud_overcast`, 0이면 셰이더 분기 없음).
  - `DirectionalLight`: 조도 ×(1 − 0.85·rain)(1 − 0.6·fog)(1 − 0.1·wind).
  - 볼류메트릭 안개(`PostProcessVolume`): `fog_density` += 0.02·fog + 0.003·rain, `fog_height_falloff` → min(저작 값, 0.02)(안개가 높이 퍼짐).
  - 식생 바람(`WindSettings`, 없으면 꺼진 기본값에서 시작): wind 또는 rain이 0보다 크면 켜고 `strength` = s(1 + 0.5·w) + 0.25·w + 0.05·r, 돌풍 → max(g, 0.75)(식생 G-Buffer 비용이 흔들림 세기에 비례해 늘어남: 경로 D에서 0.6 → 1.1이면 +0.28 ms, 2.6이면 +0.8 ms. 그래서 강풍도 세기는 약 1.9배까지만 올리고 돌풍·스크롤로 보탬), `scroll_speed` ×(1 + 1.5·w).
  - 젖음(`SurfaceWetness`, 없으면 0에서 시작): `wetness` = max(저작 값, 0.85·젖음), `puddle_coverage` = max(저작 값, 0.45·젖음), `rain_intensity` = max(저작 값, rain).
  - 바다(`WaterSurface`): 바람 U' = lerp(U, max(U, 20), wind) + 3·rain, `choppiness` = min(c + 0.6·w + 0.15·r, max(c, 1.5)). FFT h0는 다시 만들지 않습니다(이유: `docs/experiments/phase_b3/IMPOSSIBLE.md`). 대신 해상 상태 Hs 비(U'/U, 1~3으로 자름)를 GPU 스펙트럼 진폭(`WaterFftConstantsGpu.weather.x`)과 Gerstner 파고에 곱하고, 흰 물결 문턱은 U'로 옮깁니다.
  - 소리: 앰비언스 파라미터 `weather.rain`·`weather.wind`·`weather.fog`·`weather.wetness`를 값이 바뀔 때만 오디오 스레드로 보냅니다. 오디오 수집(`audio_gather`)은 같은 함수로 바람·젖음·바다 바람을 적용해 `proc:wind`·`proc:rain`·`proc:waves` 구동값이 날씨를 따릅니다.
  - GPU 입자: 아래 렌더 문서 02 §9.
- MCP: `weather.set`/`weather.get`(문서 05). 예: `"Weather": { "state": "rain", "intensity": 0.7, "transition_s": 30 }`.

### 촉각 상호작용·충돌음 (`Interactable`, `Interactor`, `ImpactAudio`, 항목 194)
모두 선택 컴포넌트이며, 장면에 없으면 런타임은 이 경로에 들어가지 않습니다(기존 장면 비트 동일).
- **`Interactable`**(동적 `RigidBody` + 박스/볼록 `Collider` 루트 엔티티): `kind` `prop`(CCD 던지기 소품) | `door`(`pivot`·`axis` 엔티티 로컬 경첩, `limit_min/max` rad) | `drawer`(`axis` 슬라이더, 한계 m) | `valve`(자유 경첩, `target_turns` 회전 수, 각 펼침으로 셈) | `cable_plug`(`cable_anchor` 월드점까지 `cable_length_m` 줄, `socket` 엔티티 `snap_radius_m` 안에서 꽂힘, 손 0.25 m 당기면 빠짐). `friction`(N·m 또는 N), `max_grab_force_n`(0 = Interactor 값), `closed_transmission_db`(문, 기본 −35 dB: 닫힌 문(|각| < 0.05 rad)만 음향 BVH 벽으로 들어가고 열린 문은 빠짐). 실시간 `value`(각 rad / 이동 m / 회전 수 / 소켓 거리)·`done`을 매 스텝 되씁니다. 관절은 스폰 자세 기준으로 만듭니다.
- **`Interactor`**(카메라·캐릭터 엔티티, 첫 활성 1개): `reach_m` 2.5, `drag_m_per_px` 0.0025, `grab_mode` `spring`(Jolt 6DOF 위치 모터, 기본) | `pd`(직접 PD 힘), `spring_hz` 6, `max_force_n` 500, `break_distance_m` 0.9, `throw_speed_mps` 8. 화면 중앙 광선(캐릭터 자식 카메라면 부모 몸은 무시)으로 잡고, 문·서랍·밸브는 마우스 이동으로 손을 끌며(이때 `captures_mouse`, 플레이어는 카메라 스크립트에 마우스 이동을 주지 않음), 소품·플러그는 시선 앞에 들고 다닙니다. 손 목표는 프레임 안 서브스텝에 걸쳐 보간합니다.
- **`ImpactAudio`**(장면 전역, 첫 활성 1개): 추정 임펄스 j = (1+e)·v_n / (1/m_a + 1/m_b)가 `min_impulse` 이상인 첫 접촉마다 `clip`(기본 `proc:impact`)을 접촉점에서 재생합니다. `proc:impact`이면 `strength` = (j − min)/(full − min)(12단계), `size` = log10(1+m)/2(8단계), `seed`를 붙입니다. 다른 클립은 볼륨으로 세기를 냅니다. `modal:<재질>`(metal·glass·stone·wood·concrete·casing·bell_bar, 항목 219, `YR_ENABLE_AUDIO_GEN` 빌드만)이면 `impulse`·`speed`(법선 속도)·`mass`(무거운 쪽)·`size`(콜라이더 지름/길이)·`seed`를 연속값으로 붙여 재질 모달 합성 보이스를 믹싱 스레드에서 스트리밍하고, 볼륨은 0.35 + 0.65·세기입니다. 초당 `max_per_second`(토큰 버킷, 0.25초 버스트), 스텝당 접촉 64개 중 강한 순 3개까지만 재생합니다(메인 스레드 음성 생성 비용 상한, 나머지는 `impacts_limited`).
- **렌더 보간**(`EngineRuntime::set_render_interpolation`, 기본 꺼짐; 플레이어 `--interpolate`): 동적 강체는 직전·최신 스텝 사이를 위치 선형·회전 slerp, 캐릭터는 위치만 `render_alpha`(`FixedStepClock::alpha`)로 섞어 그리고 프레임 뒤 원래 값으로 비트 그대로 되돌립니다(시뮬레이션 해시 불변).
- MCP: `interact.input`·`interact.status`·`physics.stats`·`level.sightline`(문서 05). 예제: `samples/upsilon/upsilon_core.yun.scene.json`.

### 기계·케이블·다이제틱 단말기·물리 레이어 (항목 195, Phase C2)
모두 선택 컴포넌트·필드이며 기본값이면 기존 경로와 비트 동일합니다.
- **`HydraulicPiston`**: 엔티티(실린더)가 자기 원점을 축으로 매 스텝 로컬 +Y를 `target` 엔티티 월드 위치로 돌리고, 자식 `rod`를 +Y로 `거리 − rod_offset_m`만큼 밀어 로드 끝을 대상에 붙입니다(스키닝 없는 강체 계층). `extension`(m)을 되씁니다.
- **`PressureDoor`**: `locked → equalizing → unlocking → opening → open` 연출 상태 기계. `trigger`(Interactable, 예: 밸브)가 `done`이 되거나 `command`가 `"open"`이면 시작합니다. equalizing(`equalize_s`): `steam` ParticleEmitter 켬, `status_lights` 호박색 깜빡임. unlocking(`unlock_s`): `bolts`를 로컬 +X로 `bolt_travel_m` 이동. opening: Jolt 슬라이더 모터(`motor_force_n`, `motor_hz`, 목표 `open_speed_mps` 경사)가 `leaf_a`는 +`axis`, `leaf_b`는 −`axis`로 `travel_m`만큼 엽니다. 동적 바디이므로 장애물이 있으면 모터 힘에서 멈춥니다. `status_lamps` [locked, busy, open] 중 현재 하나만 보입니다. 상태·`state_time_s`·`open_fraction`은 저장됩니다.
- **`Cable`**: XPBD 입자 사슬(렌더 전용, 다른 물체는 케이블과 충돌하지 않음). 양 끝 입자는 `start`/`end` 엔티티(+로컬 오프셋, 동적 강체 포함)의 물리 스텝 뒤 월드 위치에 고정(클램핑)하고, 서브스텝 동안 직전 위치에서 선형으로 옮깁니다. 두 앵커 바디는 케이블 충돌에서 뺍니다. `length_m`, `segments`, `radius_m`, `stretch_compliance`(0 = 늘어나지 않음), `bend_compliance`, `damping`, `substeps`(기본 6), `collide`(입자당 광선; 스텝마다 케이블 AABB 브로드페이즈 1회로 후보 바디를 모은 뒤 서브스텝은 후보만 광선 검사), `friction`. 앵커가 멈추고 최대 입자 속도가 0.02 m/s 미만으로 30스텝 이어지면 잠들어 비용이 0이 됩니다. 초기 배치는 호 길이 등간격 포물선을 충돌 표면 위로 드레이프합니다. 서로 반지름만큼 겹치는 세그먼트 원기둥 드로로 그립니다.
- **`DiegeticScreen`**: 이름 `name`(없으면 엔티티 id)의 렌더 투 텍스처. 컴퓨트 패스가 `columns`×`rows` 고정폭 격자에 MSDF 글리프로 `lines`를 그리고, 재질은 텍스처 경로 `rtt://<name>`으로 샘플합니다. 줄 안의 `{Entity.value}`/`{Entity.done}`/`{Entity.state}`/`{Entity.open}`은 실시간 Interactable·PressureDoor 값으로 바뀝니다(항목 196: `AiStalker`·`AiDirector`도). `!`로 시작하는 줄은 `alert_color`, `#`은 `accent_color`. `scanlines`, `vignette`, `cursor`, `refresh_hz`(실시간 값 재그림 빈도), `font`(TTF, 비우면 시스템 고정폭).
- **`RigidBody.ccd`**(기본 false): Jolt `LinearCast` 연속 충돌 검출. 기본은 이산 + Speculative 접점이며 빠른 투척체·격벽 문 리프만 켭니다.
- **`Collider.group`**: 오브젝트 레이어 `""`(자동: 정적 → static, `Interactable` 있음 → interactable, 그 외 → prop) | `static` | `prop` | `interactable` | `player` | `ai_sensor` | `debris`. 정적 바디는 `ai_sensor`가 아니면 항상 STATIC, `collides: false`는 비충돌 레이어. 알 수 없는 값은 바디 생성 오류입니다. 브로드페이즈 레이어는 정적/움직임 2개를 유지합니다. 충돌 매트릭스(1 = 충돌):

| | STATIC | PROP | INTERACTABLE | PLAYER | AI_SENSOR | DEBRIS |
|---|---|---|---|---|---|---|
| STATIC | 0 | 1 | 1 | 1 | 0 | 1 |
| PROP | 1 | 1 | 1 | 1 | 1 | 0 |
| INTERACTABLE | 1 | 1 | 1 | 1 | 1 | 0 |
| PLAYER | 1 | 1 | 1 | 1 | 1 | 0 |
| AI_SENSOR | 0 | 1 | 1 | 1 | 0 | 0 |
| DEBRIS | 1 | 0 | 0 | 0 | 0 | 0 |

  잔해는 정적 지형과만 부딪혀 플레이어·소품을 밀지 않고, AI 센서는 움직이는 것만 감지합니다. 캐릭터 쿼리는 PLAYER 레이어 필터를 씁니다.
- **`Collider.enhanced_edges`**(기본 false): Jolt Enhanced Internal Edge Removal. 두 바디 중 하나만 켜도 적용되므로 정적 바닥·벽 메시에 켭니다(타일 바닥 이음매 걸림 제거, 측정은 `docs/experiments/phase_c2/LOG.md`).
- **`Collider.center`**: 엔티티 로컬 도형 오프셋(Asset Conditioner 프록시가 피벗과 다를 때). **`Collider.mesh`**: `mesh`/`convex` 충돌 모델을 `MeshRenderer.mesh` 대신 이 파일로(예: 조건화된 `*.collision.glb` hull 컴파운드).
- **`PostProcessVolume.debug_view`**(0 끔): 톤맵 끝의 시선 설계 디버그 뷰. 1 = Value Check(L* 흑백), 2 = 채도 히트맵(HSV 채도, 0 검정 → 파랑 → 초록 → 노랑 → 1 빨강), 3 = L* 5단 존.
- **`Interactor.show_hand`/`hand_material`**: 잡는 동안 어깨에서 손 앵커까지 두 뼈 IK 1인칭 팔(렌더 전용). 플레이어 HUD는 화면 중앙에 상태 레티클(점 / 펼친 손 = 잡을 수 있음 / 주먹 = 잡는 중)을 그립니다.
- **델타 세이브**(`yr::make_scene_delta`/`apply_scene_delta`, `scene_delta.hpp`): 기준 장면 문서 대비 엔티티 id별 JSON merge patch(삭제 null, 추가 엔티티 배열, settings 패치)만 담은 `yun.scene.delta` 1.0 문서. 적용 결과는 장면 파서로 다시 검증합니다. MCP `scene.save_delta`/`scene.load_delta`(문서 05). 예제: `samples/upsilon/upsilon_v2.yun.scene.json`.

### 청각 스텔스 AI·동적 NavMesh (`AiNavigation`, `AiDirector`, `AiStalker`, 항목 196, Phase C3)
모두 선택 컴포넌트이며 없으면 AI 단계가 돌지 않아 기존 장면과 비트 동일합니다. 런타임은 물리 스텝 뒤(`interaction_post_physics`)에 `yr_ai::AiWorld`를 한 번 돌립니다.
- **`AiNavigation`**(장면에 하나): Recast 타일 NavMesh 설정(`cell_size_m` 0.1, `cell_height_m` 0.05, 에이전트 `agent_radius_m` 0.35·`agent_height_m` 1.8·`agent_climb_m` 0.35, `tile_size_m` 4). 정적 박스 콜라이더(트리거 제외)로 굽고, 움직이는 문짝(`PressureDoor` 리프, `Interactable` 문, `dynamic_obstacles`면 모든 동적 박스)은 장애물입니다. `rebuild`: `tiles`(기본, 바뀐 타일만 다시 굽기, 스텝당 `max_tiles_per_step` 1) | `full` | `flags`(폴리곤 통행 플래그만 끔). `PressureDoor` 리프는 상태가 `open`이 될 때까지 닫힌 자세로 보고 `closing`이 시작되면 바로 닫힌 자세로 돌아갑니다(이동 중 매 스텝 재빌드 방지). `avoidance`: `rvo2`(기본, ORCA) | `detour_crowd` | `none`. `debug_draw`는 예약 필드(아직 그리지 않음).
- **`AiDirector`**: `player`(없으면 `Interactor` → `CharacterController` 엔티티), `wake_door`(이 `PressureDoor`가 `locked`를 벗어날 때까지 `dormant`). 긴장도(추적 중 1, 아니면 가장 가까운 추적자 근접도 `proximity_m` 기준)가 `tension_rise`/`tension_decay`로 움직이고, 단계 `dormant → build_up → peak`(`peak_threshold`, `peak_hold_s`) `→ relax`(`relax_s`, 추적자 후퇴 명령 + 플레이어 `relax_distance_m` 안의 소음·순찰점 거부) `→ build_up`. build_up에서 `hint_interval_s`마다 가장 가까운 대기 추적자에게 플레이어 주변 `hint_radius_m` 지점을 조사시킵니다. 소음 크기: 발소리 `footstep_{sneak,walk,run}_db`(속도 `sneak_speed_mps`/`run_speed_mps` 기준, 보폭마다 한 번, 8 m/s 초과 순간이동은 무음), 압력 문 상태 전환 `door_db`, 충돌 임펄스 `impact_db_min/max`(스텝당 가장 센 3개). 라이브 필드(`phase`, `tension`, `phase_time_s`, `hint_timer_s`, `hints`, `rng`)는 저장됩니다.
- **`AiStalker`**: 순찰 `patrol`(웨이포인트 엔티티 id 순환). 청각: 소음마다 `query_sound_attenuation`(음향 BVH 투과·회절, 들리는 위치 = 회절 모서리) 결과가 `hearing_threshold_db`를 넘으면 그 방향을 시드 오차(`position_error_m`, 클수록 덜 정확)로 조사(`investigate`, 여유 15 dB 이상이면 달림) → `search`(`search_radius_m`, `search_s`) → `return`. 시각: `sight_range_m`·`sight_fov_deg`·눈 높이 `eye_height_m`, 같은 BVH로 가림 판정(1.6 m 안은 시야각 무관), 노출이 쌓이면 `chase`, `lose_s` 동안 못 보면 `search`, `catch_radius_m` 안이면 잡음(`catches` 증가) 후 `recover`(6 s 후퇴, 보고 듣지 않음). 디렉터 relax는 `retreat`(플레이어에서 가장 먼 순찰점)로 덮어씁니다. `body` 자식은 걸음에 맞춰 흔들립니다(렌더 전용). 라이브 필드(`state` 등)는 저장되고 단말기 `{Stalker.state}`로 보입니다(`open`/`bar`는 `awareness`, `AiDirector`는 `phase`/`tension`).
- 키는 엔티티 이름 해시라 `scene.patch`·델타 로드로 엔티티가 새 id로 다시 만들어져도 장애물·에이전트·문 상태가 이어집니다. MCP: `ai.status`, `ai.noise`, `nav.path`(5절).

### 캐릭터 코어 (`SkinnedCharacter`, `VatCrowd`, 항목 202, Phase D1-a)
모두 선택 컴포넌트이며 없으면 캐릭터 상태·RDG 패스·GPU 리소스를 만들지 않아 기존 장면과 비트 동일합니다. 캐릭터 파일은 Character Conditioner가 만든 `*.character.json`(GLB·디폼 레이어·트위스트 정의·클립 이름)입니다.
- **`SkinnedCharacter`**: `path`(월드 웨이포인트, `loop`)를 `speed_mps`·`turn_rate_deg`로 따라 걷고(정지점 `pause_s`), 루프가 아닌 경로의 끝에서는 정지 클립을 남은 거리로 맞추고(거리 매칭) `reach_at_end`면 손 뻗기 접촉 이벤트를 `reach_contact_s`에 맞춥니다(타임 워핑). 지면은 물리 레이캐스트, `foot_ik`(2본 해석해 기본, `ik_solver: "fabrik"` 비교), `lod`(`auto` = 화면 높이로 갱신 간격 1/2/4프레임과 메시 LOD 0/1/2, `full`/`half`/`quarter` 고정), `twist`(`deform` 트위스트 본 | `rigid` 순수 LBS 비교), `pose_clip`·`pose_time_s`(검수용 정지 포즈). 재질은 `material` 파일 또는 `base_color`·`roughness`·`metallic`·`emissive`. `ray_traced`면 RT BLAS에 들어갑니다(매 스키닝 프레임 refit). 라이브 필드 `state`(idle/walk/stop/reach)·`waypoint`·`state_time_s`는 저장됩니다. 시뮬이 멈춘 프레임(dt 0)은 직전 걸음 상태를 유지합니다.
- **`VatCrowd`**: 엔티티 원점 둘레 `extent` 사각형에 `count`명을 시드 리젝션 샘플링(`min_spacing_m`)으로 놓고, `clip`을 `fps`로 한 번 구워(VAT, 정점·프레임당 16 B) 인스턴스마다 위상을 달리해 재생합니다(`playback`). 메시 LOD별 인스턴스 드로 최대 3개, 그림자는 가장 낮은 LOD, RT 제외.
- **입력 상한(항목 207, `animation/character_limits.hpp`)**: `SkinnedCharacter`는 웨이포인트 ≤ 1024개(좌표 유한, \|x\| ≤ 1e5 m), `speed_mps` [0, 50], `turn_rate_deg`·`pause_s`·`reach_contact_s`·`pose_time_s`는 유한하고 범위 안이어야 합니다. `VatCrowd`는 `count` ≤ 4096, `extent`·`min_spacing_m` 유한 [0, 1e4], `fps` [1, 120], \|`playback`\| ≤ 100이고, VAT 굽기는 4M 정점-프레임(64 MiB) 이하입니다. 어긋난 캐릭터·군중은 그 엔티티만 건너뛰고 한 번 경고합니다(`character.status` `skipped`·`skip_error`). 프레임과 다른 캐릭터는 그대로 돕니다.
- **소프트 조직(항목 204, Phase D1-b)**: `SkinnedCharacter::soft_tissue`(빈 문자열 = 끔, `all` 또는 `face,biceps_l,biceps_r,belly` 쉼표 목록), `soft_activation`(수동 부위 근육 활성화 0~1, 이두는 팔꿈치 굽힘에서 자동), `soft_substeps`(기본 4). 부위는 처음 켤 때 빌드하고 URO 간격 1일 때만 돕니다. 끄면 비트 동일.
- **재봉 의복(Phase I-1b)**: `SkinnedCharacter::garments`(빈 문자열 = 끔, 또는 장면 기준 `.garment.json` 경로의 쉼표 목록, 안쪽 옷부터 최대 4벌). 처음 보일 때 몸 메시 위에 봉제·드레이프하고(`load_ms`), 이후 포즈가 바뀌는 프레임마다 XPBD로 풀어 표시 메시를 `character_skinning` 패스로 올립니다. 켜면 URO 간격은 1로 고정됩니다. 0.05초를 넘는 스텝이나 순간 이동은 드레이프에서 다시 시작합니다. 재질은 의복 파일의 `material`. 파일이 잘못되면 옷만 빠지고 캐릭터는 그립니다(`skip_error`). 끄면 비트 동일.
- **가닥 머리카락(Phase J-1)**: `SkinnedCharacter::hair`(빈 문자열 = 끔, 장면 기준 `.hair.json` 레시피 경로, `auto` = Character Conditioner가 `*.character.json`에 적은 레시피). 처음 보일 때 두피에 가닥을 심고(CPU 약 0.5~1.3초, `load_ms`) 머리 관절에 강체로 붙입니다. 레시피는 `scalp`·`style`·`clump`·`curl`(`none`|`helix`|`wave`)·`frizz`·`look`이며 모르는 키와 범위 밖 값은 거부합니다(`animation/hair_groom.hpp`). 레시피가 잘못되면 머리카락만 빠집니다(`skip_error`). 끄면 비트 동일.
- **피부와 눈(Phase J-3)**: `SkinnedCharacter::skin`(빈 문자열 = 끔, 장면 기준 `.skin.json` 레시피 경로). 처음 쓸 때 얼굴 랜드마크로 입술·눈썹·눈꺼풀 자리를 찾고, 눈꺼풀 가장자리에 맞춘 안구와 정점별 피부 두께를 한 번 만듭니다. 메시·리그는 바꾸지 않습니다. 얼굴을 못 찾은 캐릭터는 피부만 적용됩니다. 레시피가 잘못되면 한 번 경고하고 원래 재질로 그립니다. `SurfaceFx`가 표면을 바꾸는 동안에도 원래 재질입니다.
- **변형 보정(Phase J-2b)**: `SkinnedCharacter::pose_correctives`(0 = 끔, ~1, `*.character.json`이 가리키는 `.correctives.bin`의 세기), `joint_limits`(해부학적 관절 범위로 제한), `self_collision`(몸에 파고든 팔만 어깨를 돌려 밀어내고 시간으로 부드럽게). 자세 보정은 URO 간격 1에서만 돌고 한 명에 CPU 약 0.6 ms입니다. 보정 파일이 없거나 잘못되면 보정만 빠집니다. 끄면 비트 동일.
- MCP: `character.status`, `character.drive`(5절).

### 포렌식 (`ForensicScan`, `ForensicScannable`, `ForensicOverlay`, `ForensicHologram`, `ForensicTimeline`, `Destructible`, 항목 205, Phase D1-c)
모두 선택 컴포넌트이며 기본 꺼짐(`ForensicScan.active = false`)입니다. 하나도 없으면 포렌식 상태·패스·GPU 리소스를 만들지 않고, 모두 꺼져 있으면 패스를 등록하지 않아 기존 장면과 비트 동일합니다.
- **`ForensicScan`**: `active`면 `origin_camera`(또는 `origin`)에서 `wave_speed_mps`로 퍼지는 파동이 `range_m` 안의 `ForensicScannable`을 지나며 드러냅니다(`revealed` 저장). `outline_px`, `xray`(가려진 외곽선 점선), `mask`(`id` | `jittered` 비교). `wave_time_s`는 실시간 시계(일시정지·스크럽 중에도 진행).
- **`ForensicScannable`**: `category`(`evidence` 주황 · `hazard` 빨강 · `person` 초록 · `clue` 청록) 또는 `color`. 같은 엔티티의 `MeshRenderer` 메시, 없으면 `SkinnedCharacter`의 스키닝된 정점을 그립니다.
- **`ForensicOverlay`**: `text`·`detail` 라벨(앵커 = 엔티티 위치 + `anchor_offset`), `trajectory` 월드 폴리라인(`line_width_px`).
- **`ForensicHologram`**: `mesh`를 프레넬 홀로그램으로 그립니다(`color`, `intensity`, `fresnel_power`, `scanline_density`, `flicker`, `prepass`).
- **`ForensicTimeline`**: 렌더 프레임마다 `record_hz` 주기 키프레임을 `duration_s` 링 버퍼에 남깁니다(캐릭터 팔레트, 루트 동적 강체, 파편). `mode: "scrub"`이면 시뮬 스텝이 일시정지 스텝으로 바뀌고(물리를 거꾸로 돌리지 않음) 렌더만 첫 키프레임 기준 `time_s`의 캐시 포즈를 씁니다. 스크럽 포즈는 저장하지 않습니다.
- **`Destructible`**: `source`(`box` = `half_extents` | `mesh` = `MeshRenderer`)를 `pieces`개 보로노이 조각으로 나눕니다(`seed`, `impact_point` 쪽으로 `impact_bias`만큼 모음). `fracture: "prefracture"`는 장면 로드 때, `runtime`은 깨지는 순간 나눕니다(비교). `broken`(MCP `forensics.break`)이면 `MeshRenderer`를 숨기고 조각을 `debris` 그룹 동적 바디(정적 지오메트리와만 충돌, 부피 × `density_kg_m3` 질량)로 만들어 `impulse` 방사 임펄스를 줍니다. 조각은 래스터 전용(RT 제외), 재질은 `material` 또는 `MeshRenderer` 재질.
- MCP: `forensics.status`, `forensics.scan`, `forensics.timeline`, `forensics.break`(5절).

### 내러티브·카메라 디렉터·텔레메트리 (`NarrativeDirector`, `NarrativeClue`, `CameraDirector`, `CameraShot`, `GreyboxTelemetry`, 항목 208, Phase D1-d)

- **`NarrativeDirector`**: `graph`(장면 폴더 기준 `*.yun.narrative.json`, 스키마 `yunreal.narrative/1`: 사실·미터·노드 `clue`/`deduction`/`dialogue`/`event`/`ending`, `requires_all`·`requires_any`·`forbids`·`meter_min`·`meter_max`·`sets`·`meter_add`, 노드별 힌트 3개)를 읽어 상태를 돌립니다. 사실은 더하기만, 노드는 한 번만, 엔딩이 장면을 끝냅니다. `fired`(저장)로 진행을 재생합니다. 힌트: `hint_thresholds_s` 유휴 초(기본 45/90/150), 실패마다 `hint_failure_scale` 배(최소 `hint_min_scale`), 유휴 스캔 `hint_scans_per_level`회마다 한 단계, `hint_highlight`면 2단계부터 대상 단서에 `Highlight`. 대상은 미터를 뺀 완화 계획의 다음 노드.
- **`NarrativeClue`**: `node`. `on_scan`이고 같은 엔티티의 `ForensicScannable`이 스캔으로 드러나면 노드를 발화합니다.
- **`CameraDirector`**: Camera 엔티티에. `target`(따라갈 엔티티), `partner`(대화 상대), `focus`(스캔 초점), `mode`(`stack` 우선순위 스택 | `fsm` 블렌드 트리 비교), `arm_length`, `pivot_height`, `probe_radius`(스프링 암 스피어 캐스트, 0 = 레이), `blend_s`, `collide`. 샷: 탐색 0 < 스캔 10 < 대화 20(180° 규칙 유지) < 컷신 30. 전환은 현재 포즈에서 블렌드, 직선 경로가 막히면 컷. 탐색은 대상 방향을 초당 90°까지만 따라가고(지연), 넓은 소프트 구(0.45 m)로 미리 암을 줄입니다.
- **`CameraShot`**: `active`이면 이 엔티티 Transform을 컷신 샷(`priority`, `fov_deg`, `look_at`)으로 요청합니다.
- **`GreyboxTelemetry`**: `target`의 동선·체류(`origin`, `cell_m`, `cells_x`×`cells_z` 격자), 주 카메라 중심 레이 시선 히트맵·엔티티별 시선 시간, 가장 가까운 단서의 장소별 시간을 `sample_hz`로 기록(MCP `camera.telemetry`).
- 모두 기본 꺼짐(컴포넌트 없음)이고, `enabled: false`/`active: false`면 출력은 컴포넌트가 없을 때와 비트 동일. MCP: `narrative.*`, `camera.*`(5절).

### 복셀 볼륨 (`VoxelVolume`, 항목 213, Phase E3)
- 기본 없음. 첫 번째로 켜진 `VoxelVolume`만 씁니다. 카메라 주변 `view_distance_m` 상자 안을 32³ 셀 청크로 나누고, 청크 크기 대비 거리(`lod_split_factor`)로 LOD 0~`lod_count-1` 잎 청크를 고릅니다(이웃 LOD 차 ≤ 1). SDF는 `shape`(`terrain` = `yr::noise` fBm 높이장 + `cave_*` 3D 노이즈 동굴, `blob` = 노이즈 구)와 편집(구 추가/삭제)으로 정해지고, 청크마다 Transvoxel 정규 셀 + LOD 경계 전이 셀로 메싱합니다. 이웃 청크 정점은 월드 정수 좌표 순서로 보간해 비트 단위로 같으므로 균열이 없습니다.
- 메싱·SDF 표본은 `workers`개 워커 스레드에서 돌고, 메인 스레드는 완성된 세트를 공유 VB/IB 페이지(12 MiB + 6 MiB 단위, first-fit 범위 할당)에 올려 청크당 `PbrDrawItem`(G-버퍼·CSM 기존 경로, `material` 알베도 3축 투영 또는 `color`/`roughness`)으로 그립니다. 보이는 청크는 바로, 나머지는 프레임당 0.25 ms 예산으로 올리고, 업로드가 끝날 때까지 LOD 세트 교체를 미룹니다. 반환한 버퍼 범위는 4프레임 뒤 재사용합니다.
- `generate_collider`(기본 켬)면 LOD0 청크마다 meshoptimizer로 단순화(오차 `voxel_size_m/6`, 경계 잠금)한 정적 메시 바디(`layer`, `friction`, `user_data` = 엔티티 id)를 만듭니다. 셰이프 조리는 워커, 바디 생성은 메인 스레드이며 교체된 셰이프는 `PhysicsWorld::release_mesh_shape`로 캐시에서 비웁니다. LOD1 이상 청크에는 콜라이더가 없습니다.
- 편집은 MCP `voxel.edit`(아래 05 문서)로 하며 저장되지 않습니다(장면 파일에는 생성 매개변수만). `debug_lod_colors`는 LOD별 색(0 빨강, 1 초록, 2 파랑, 3 노랑)을 칠합니다. 컴포넌트를 지우거나 `enabled: false`면 GPU 버퍼·바디·셰이프를 모두 해제합니다.

### 공간 트리거 (`TriggerVolume`, `TriggerActor`, 항목 239, Phase G2-c)

둘 다 없는 장면은 고정 스텝마다 컴포넌트 수만 확인하고 끝납니다.

- `TriggerActor`: 볼륨에 걸리는 쪽. `radius`·`height`로 엔티티 원점(발)에서 위로 선 캡슐을 만들고, `layer`(비트)를 볼륨의 `mask`와 비교합니다.
- `TriggerVolume`: `shape`(`box`는 `half_extents`와 회전, `sphere`는 `radius`), `require_tags`(하나라도 있어야 함, 비우면 전부 허용), `exclude_tags`(하나라도 있으면 제외), `mask`, `one_shot`, `cooldown_s`, `sequence`(Enter 때 재생할 `*.yun.seq.json`, 장면 폴더 기준), `spent`(한 번 쓴 볼륨. 저장·불러오기에 남음).
- 이벤트는 직전 스텝과 이번 스텝의 겹침 집합 차이로 만듭니다. Enter와 Exit는 항상 짝이 맞고, Stay는 안에 있는 쌍의 누적 시간으로 읽습니다. 쿨다운은 재생만 막는 것이 아니라 Enter 자체를 막습니다.
- 강제 Exit: 순간이동(`trigger.teleport` 또는 한 스텝 2 m 초과 이동), 배우·볼륨 삭제, 볼륨 끔, 필터 변화. 이유가 이벤트에 남습니다. 순간이동 뒤 같은 볼륨 안에 도착하면 Exit 다음에 Enter가 다시 나옵니다.
- 쌍은 엔티티 이름으로 기억하므로 `scene.patch`로 엔티티를 다시 만들어도 Enter가 중복되지 않습니다.

### 컷신 시퀀스 (`*.yun.seq.json`, 항목 239)

형식은 `schemas/yun.sequence.schema.json`(알 수 없는 키는 오류). 트랙은 `camera`, `animation`, `transforms`, `dialogue`(자막·음성·립싱크), `audio`, `lights`, `events`입니다.

- **결정적 탐색**: `events`를 뺀 모든 트랙의 값은 시간만의 함수입니다. 앞으로 재생하든 뒤로 뛰든 같은 시각이면 상태 해시가 같습니다. 적분으로 이어 붙이는 값이 없습니다.
- **이벤트**: 단계마다 `wait_s` 뒤 도구 하나를 부르는 F2 코루틴입니다. 부를 수 있는 도구는 게임플레이용 허용 목록뿐입니다(파일·캡처·장면 로드는 제외). 탐색은 이벤트를 부르지 않습니다.
- **Mandatory-on-Skip**: `mandatory: true` 이벤트는 재생당 정확히 한 번 실행됩니다. 건너뛰면 아직 안 돌았거나 도는 중인 것만 남은 단계를 기다림 없이 실행하고, 나머지 이벤트는 버립니다. `on_end: keep` 트랙은 건너뛰어도 마지막 키에 놓입니다.
- **끝내기**: 자연 종료는 `blend_out_s` 동안 게임 카메라로 이어지고, 건너뛰기는 컷입니다. `stop`은 중단이라 원래 값으로 되돌리고 필수 이벤트도 실행하지 않습니다.
- **입력**: `block_input`이면 입력 컨텍스트 `sequence`(우선순위 20, 아래 층 차단)가 올라가고 `camera.look`도 거절됩니다. 건너뛰기는 Space / 패드 B 0.6초 길게.

### 범용 셰이더 효과 (`SurfaceFx`, `ScreenFx`, Phase I-4, 모두 기본 꺼짐)

- `SurfaceFx` (`MeshRenderer`나 `SkinnedCharacter` 엔티티에): `dissolve`(진행도 0 온전 ~ 1 사라짐, 마스크 `noise`·`fluid`·`sweep`·`radial`·`cutaway`, 테두리 색·강도, `stealth` 굴절 망토), `fluid`(2D 유체 레이어: `source`·`viscosity`·`speed`·색 2개·타일·좌표계), `see_through`(가려졌을 때 보이는 실루엣).
- `ScreenFx` (아무 엔티티 하나, 첫 번째만 적용): `reveal`(진행도 1 보임 ~ 0 가려짐, 3D 화면 또는 UI 레이어), `distortion`(`heat`·`underwater`·`glass`), `backdrop`(3D 위, UI 아래의 유체 배경), `transition`(장면 전환·홀드 입력의 룩).
- `transition.enabled`이면 `begin_scene_transition`이 만든 장면 전환을 그대로 따라가며, 옛 장면의 마지막 화면을 얼려 두고 새 장면이 준비되면 드러냅니다. 검은 페이드에 가리지 않도록 `cover = none`과 함께 쓰십시오.
- `edge_intensity`와 `fluid.intensity`는 노출의 영향을 받는 HDR 발광 배수이고, `ScreenFx`의 색은 톤매핑 뒤의 표시 값입니다.
- 예제: `samples/fx/fx_showcase.yun.scene.json`(효과는 모두 꺼진 상태로 저장).

### 그림체와 투영 (`RenderStyle`, `Camera.projection`)

- `RenderStyle` (아무 엔티티 하나, 첫 번째만 적용): `preset`(`photoreal` 기본·`cel_shading`·`retro_3d`·`pixel_art`·`sketch`·`watercolor`·`1bit`·`wireframe`), `strength`, `outline`, `pattern_scale`, `pixel_height`, `levels`, `ink`·`paper`(선형 RGB). 0이나 생략은 프리셋 기본값입니다. 검사는 `validate_render_style`.
- `Camera.projection`: `perspective`(기본), `orthographic`(`Transform` 방향의 평행 투영), `isometric`(`iso_target` 엔티티 + `iso_focus`를 `iso_yaw_deg`·`iso_pitch_deg`에서 보는 쿼터뷰). `ortho_height_m`은 화면 아래에서 위까지의 미터입니다. `isometric`은 카메라의 `Transform`을 쓰지도 바꾸지도 않으므로 `perspective`로 되돌리면 원래 화면이 나옵니다.
- 카메라 행렬을 직접 만드는 코드는 `ecs::camera_pose`·`ecs::camera_projection`(`render_style.hpp`)을 쓰십시오.

### DirectionalLight 그림자 거리
- `shadow_max_distance`(미터, 기본 120): CSM 4단을 `min(camera.far_plane, shadow_max_distance)`까지 4%·12%·36%·100% 위치에서 나눕니다. 0 이하이면 이전 분할(카메라 far가 250m 이상이면 10/30/90/250m)을 씁니다. 상한 너머에는 방향광 그림자가 없습니다.
- `shadow_resolution`(캐스케이드 한 장의 한 변 텍셀 수, 기본 0): 0이면 렌더러 기본값(런타임 2048, 그래프 JSON `shadow_cascades`의 `fixed_width`)을 씁니다. 0이 아니면 256~4096으로 자른 값이 그래프 JSON 크기보다 우선합니다(`RenderGraph::set_resource_extent`). 볼류메트릭 안개의 CSM 텍셀 스냅도 같은 값을 씁니다. 그림자 패스 비용은 텍셀 수에 비례하므로, 노을처럼 직사광 그림자 경계가 화면에서 작은 장면은 1024로 낮춰 그림자 비용을 크게 줄일 수 있습니다(경로 D7: 식생 그림자 4패스 3.2 → 0.94 ms, FLIP 0.001 미만 증가). 낮 장면·근접 그림자가 중요한 장면은 경계가 부드러워집니다.

## 3. Minimal-Diff AI Editing Workflow (`RFC 6902 JSON Patch`)
Instead of rewriting a 5,000-line scene file and risking accidental entity deletion, AI tools apply targeted patches:
```json
[
  { "op": "replace", "path": "/entities/1/components/Transform/position", "value": [2.0, 1.5, 0.0] },
  { "op": "replace", "path": "/entities/0/components/DirectionalLight/intensity_lux", "value": 110000.0 }
]
```
`yr_scene` validates the patched JSON against the schema (using Glaze) *before* mutating the live `yr::World`, guaranteeing atomic rollback on invalid edits.

**배열 순서 보존**: 저장·inspect·patch 결과의 `entities`는 로드한 문서 순서를 유지합니다(런타임에 만든 엔티티는 뒤에 id 순). 따라서 `/entities/N/...` 인덱스 포인터가 패치 뒤에도 같은 엔티티를 가리킵니다.

## 4. 지형 컴포넌트 (`Terrain`, ECR-G01/G02)
- `Terrain`은 `Transform.position`을 원점으로 하는 하이트필드 지형입니다(회전 없음·단위 스케일 필수, 위반 시 렌더·콜라이더 모두 경고 후 생략). `.r16` 샘플 (x, z)는 `position + (x, 0, z)·sample_spacing_m`, 높이 `height_offset + height_scale·정규화값`에 놓입니다.
- 필드: `heightmap`/`heightmap_width`/`heightmap_height`, `sample_spacing_m`, `height_scale`, `height_offset`, `splatmaps`(RGBA8 1~2장, 레이어 0-3/4-7 가중치), `layers`(1~8개 `TerrainLayer{albedo, normal, orm, height, tiling_m}`), `cliff_layer`, `cliff_slope_threshold`, `blend_depth`, `macro_albedo`, `detail_fade_start_m`/`detail_fade_end_m`, `macro_tint_strength`/`macro_tint_blur_m`, `anti_tiling`, `compress_layers`, `macro_normal`/`macro_normal_strength`, `steep_detail_tiling_m`/`steep_detail_strength`, `holes`, `clipmap_cell_m`/`clipmap_levels`, `visible`, `cast_shadows`, `generate_collider`, `friction`, `layer`(쿼리 레이어 비트).
- **Hole** (`holes`, 최대 8개 `TerrainHole{min, max, cut_collider}`): 지형 로컬 XZ(미터, `Transform.position` 기준, `FoliageField.area_min/max`와 같은 좌표) 사각형 `min <= p < max` 안의 지형을 그리지 않습니다. G-Buffer, CSM 캐스터, SVT 피드백이 모두 건너뜁니다. 히어로 메시나 동굴 입구를 그 자리에 놓을 때 씁니다. 콜라이더는 기본으로 유지되고, `cut_collider: true`면 하이트필드 콜라이더에서도 뺍니다. 콜라이더 구멍은 샘플 격자 단위라 사각형 안에 완전히 들어가는 셀만 빠집니다(안쪽으로 내림, 두 모서리 셀의 대각선 반대쪽 반 셀은 남음). 스키마에서 `min`·`max`는 필수입니다. min이 max보다 작지 않거나 유한하지 않은 사각형과 유효한 것 중 9번째부터는 한 번 경고하고 무시합니다. 콜라이더도 렌더러와 같은 규칙으로 센 앞의 8개만 자르므로 보이는 땅에 콜라이더 구멍이 생기지 않습니다. `cut_collider` hole이 축마다 셀 두 개보다 좁아 자를 셀이 없으면 경고합니다. 식생(`FoliageField`)은 기본으로 hole을 보지 않고(`respect_holes`로 켬), 렌더하지 않는 해석 높이도 hole을 보지 않습니다. 예:
  ```json
  "Terrain": { "...": "...", "holes": [ { "min": [338.7, 630.5], "max": [581.1, 754.0] } ],
               "macro_tint_strength": 1.0, "macro_tint_blur_m": 4.0 }
  ```
- **근경 매크로 틴트** (`macro_tint_strength` 0~1, 기본 0 = 꺼짐): 근경 레이어 알베도에 `매크로 저주파 색 / 레이어 타일 평균(AO 포함)` 비율을 곱해, 레이어 디테일은 남기고 평균 색만 매크로를 따르게 합니다. `macro_tint_blur_m`(기본 0)은 틴트에 쓰는 매크로의 텍셀 하한(미터)입니다. 0이면 평소 매크로 샘플을 그대로 쓰고, 4면 4m보다 고운 매크로 무늬는 틴트에서 빠집니다. 매크로(`macro_albedo` 또는 `virtual_texture_pack`)가 없으면 효과가 없습니다.
- **Anti-tiling** (`anti_tiling`, 기본 `false`): 레이어 텍스처의 타일 반복 무늬를 줄입니다. 켜면 타일 2개 크기의 저주파 노이즈가 고른 무작위 UV 오프셋 두 개를 섞어 샘플하므로 이웃 타일이 서로 다르게 보입니다. 알베도·높이·법선·ORM이 같은 오프셋을 쓰고 샘플 그래디언트는 그대로라 밉 이음새가 없습니다. 전이 구간에서만 레이어 텍스처를 두 번 샘플합니다(1080p 최악 장면 +0.35~0.5ms). 꺼져 있으면 출력이 기존과 비트 단위로 같습니다.
- **컨트롤 맵** (`control_map`, 항목 213, 기본 `""` = 스플랫 경로): 하이트맵과 같은 해상도의 uint32 LE 원시 파일(`.r32`)입니다. 텍셀 = 하이트맵 샘플, 비트는 기본 레이어 27~31, 덧칠 레이어 22~26, 덧칠 블렌드 14~21(0~255), 구멍 2(나머지 무시). 지정하면 `layers`를 최대 32개까지 쓰고(`tiling_m`은 레이어마다) `splatmaps`는 무시합니다. 파일이 없거나 크기가 `heightmap_width × heightmap_height × 4`바이트가 아니면 다른 지형 에셋 오류와 같이 지형 빌드가 실패합니다. 컨트롤 맵이 `layers` 수 이상의 레이어 id를 쓰면 경고하고 그 레이어는 건너뜁니다. 구멍 비트는 렌더만 자르고 콜라이더는 그대로입니다(콜라이더까지 자르려면 `holes`의 `cut_collider`). 식생 `splat_layer` 규칙·발소리 재질은 여전히 `splatmaps`/`placement_masks`를 봅니다.
- **레이어 압축** (`compress_layers`, 기본 `false`): 레이어 `Texture2DArray` 3종을 로드할 때 CPU에서 블록 압축합니다(stb_dxt). 알베도+높이(A)는 BC3 sRGB, 노멀·ORM은 BC1이라 VRAM이 RGBA8의 약 1/6입니다(2048² × 8레이어, 밉 포함 512MiB → 85MiB). 색·노멀이 조금 양자화되므로 화면이 달라지는 옵션이고, 꺼져 있으면 기존과 같습니다. 셰이더는 바뀌지 않습니다(BC1 노멀은 Z를 그대로 담음). GPU 기능 `textureCompressionBC`는 선택 기능이라, 없는 장치에서는 `Terrain compress_layers ignored` 경고를 한 번 남기고 RGBA8로 올립니다(`DeviceCapabilities.bc_compression_supported`). 빌드가 끝나면 `Terrain GPU textures: X MiB (layer arrays Y MiB BC3/BC1|RGBA8, SVT cache Z MiB)` 로그를 한 번 남기고, `RuntimeFrameStats.terrain_texture_bytes`로도 노출합니다(하이트·스플랫·매크로·레이어 배열 밉 포함, SVT는 페이지 캐시만).
- **절차 생성** (MCP `terrain.generate`, 문서 05 2.4절): 높이 연산(노이즈·산·산맥·수력/열 침식·평탄화·호수 분지·길)과 스플랫 규칙(높이·경사·거리·흐름·노이즈·다각형 안/밖)으로 `heightmap`·`splatmaps`·`macro_albedo`·`macro_normal`을 한 번에 만듭니다. 응답의 `heightmap_width/height`, `sample_spacing_m`, `height_offset`, `height_scale`, `transform_position`을 이 컴포넌트에 그대로 씁니다. 식생은 같은 스플랫 레이어(`FoliageSpecies.splat_layer`)로 가려 심으므로, 길·빈터를 레이어로 칠하면 `placement_masks`가 따로 필요 없습니다. 원경 산 실루엣은 클립맵 단계 격자(거리 약 1/48~1/61 크기 셀)로 그려집니다.
- **매크로 노말** (`macro_normal`, 기본 `""` = 없음; `macro_normal_strength` 0~1, 기본 1): 지형 전체를 덮는 디테일 노말 텍스처입니다. 하이트맵 노말 위에 평면 레이어와 같은 Y 투영 Whiteout으로 얹으므로, 하이트맵이 이미 가진 경사는 다시 넣지 않고 그보다 고운 굴곡만 담습니다. 근경 레이어·절벽 트라이플래너도 이 노말 위에 얹히고, 거리 페이드의 목표 노말도 이것이라 원경까지 같은 굴곡이 이어집니다(거리 전환 이음새 없음). `virtual_texture_pack`을 써도 매크로 노말은 SVT를 거치지 않고 항상 이 텍스처를 직접 샘플하므로 두 경로의 노말이 비트 단위로 같습니다. 강도는 탄젠트 xy에 곱합니다. 텍스처가 없거나 강도 0이면 출력이 기존과 비트 단위로 같습니다. 텍스처를 읽지 못하면 `Terrain macro_normal skipped (...)` 경고를 자산 시그니처마다 한 번 남기고 매크로 노말 없이 지형을 그립니다. **텍스처 규격**:
  - 파일: `load_image_rgba8`이 읽는 8비트 이미지(PNG 권장. JPEG 손실은 노말에 얼룩으로 남음). 알파는 무시합니다. sRGB 변환 없이 `RGBA8_UNORM`으로 올리고, 로드 때 2×2 박스 필터 밉 체인 전체를 만듭니다(평균 노말이라 원경은 평탄으로 수렴, 모아레 없음).
  - 인코딩: `rgb = t·0.5 + 0.5`. `t`는 하이트맵 표면 기준 탄젠트 노말로 R = 월드 +X 기울기, G = 월드 +Z 기울기, B = 위. 디테일 높이 `d(x, z)`에서 만들면 `t = normalize(-∂d/∂x, -∂d/∂z, 1)`(텍셀 단위 기울기에 텍셀 크기 보정)이고, 8비트 인코딩에는 정확한 0이 없어서 (128, 128, 255)는 `t ≈ (0.0039, 0.0039, 1)`, 즉 +X+Z 쪽으로 약 0.3° 기울어진 거의 평탄한 노말입니다. 정확히 끄려면 `macro_normal`을 비우거나 `macro_normal_strength`를 0으로 둡니다. 샘플은 디코드 뒤 정규화합니다(급경사 디테일 샘플과 같음). 게임 `generate_jeju_world.bake_region`의 `macro_normal.png`(`height_to_normal`, 열 = +X, 행 = +Z)가 이 규약 그대로입니다.
  - 좌표: `macro_albedo`·`splatmaps`와 같습니다. UV = 지형 로컬 XZ / 범위(`(heightmap_width-1)·sample_spacing_m`, `(heightmap_height-1)·sample_spacing_m`). 픽셀 (0, 0)의 모서리가 로컬 (0, 0) = `Transform.position`이고, 열은 +X, 행(위→아래 저장 순서)은 +Z로 갑니다. 텍셀 i의 중심은 `(i + 0.5)/폭·범위`. 정사각일 필요도, 하이트맵 종횡비와 같을 필요도 없습니다(늘여 씀). 바깥은 클램프.
  - 투영: 위에서 내려본 평면 투영이라 수직 벽에는 텍셀이 거의 없습니다. 벽 굴곡은 아래 급경사 디테일이 맡습니다.
  - 해상도 한도: 장치의 `maxImageDimension2D`(Vulkan 보장 최소 4096, 데스크톱 GPU 대개 16384 이상). 4096² 권장, 8192²까지 실용.
  - VRAM: `폭·높이·4바이트·4/3`(밉 포함). 2048² ≈ 21.3 MiB, 4096² ≈ 85.3 MiB, 8192² ≈ 341 MiB. 로드 중에는 같은 크기의 CPU 밉 체인이 잠시 더 듭니다. SVT 사용 여부와 상관없이 상주합니다.
- **급경사 디테일** (`steep_detail_tiling_m`, 기본 0 = 꺼짐; `steep_detail_strength` 0~1, 기본 1): 절벽 레이어(`layers[cliff_layer].normal`)의 노말 맵을 이 타일 크기(미터)로 3축 트라이플래너 샘플해, 절벽 가중치(`cliff_slope_threshold`와 같은 경사 마스크)만큼 기본 노말 위에 Whiteout으로 얹습니다. 거리와 무관하게 적용되어 `detail_fade_end_m` 너머 중·원경 절벽에도 굴곡이 남고, 근경에서는 절벽 레이어 자체 타일링과 겹쳐 두 스케일이 됩니다. 새 텍스처는 필요 없습니다. 타일이 화면에서 16 px → 4 px로 줄어드는 구간은 타일 무늬 하한이 노말 맵 평균(정규화하면 평탄)으로 수렴시키므로 아주 먼 벽에서 모아레 없이 사라집니다. 절벽 레이어 타일링의 약 8배(2m → 16m)를 권장합니다. 절벽 픽셀에서만 노말 샘플 3회가 더 듭니다. 0이면 출력이 기존과 비트 단위로 같습니다.
- **식생 배치 마스크·hole** (`FoliageField.placement_masks`, `respect_holes`): `placement_masks`(RGBA8 0~2장, 기본 없음)가 있으면 종의 `splat_layer` 규칙이 렌더용 `Terrain.splatmaps` 대신 이 마스크의 채널을 읽습니다(1장째 R,G,B,A = 채널 0~3, 2장째 = 4~7. `min_splat_weight`와 비교). 바이옴(렌더 스플랫)과 식생 배치를 따로 칠할 수 있고, 렌더 스플랫 2장 제한과 무관합니다. 없으면 지금 배치와 비트 단위로 같습니다. 3장 이상이거나 파일을 읽지 못하면 경고 후 식생을 그리지 않습니다. 종의 `splat_layer`가 마스크에 없는 채널(예: 1장인데 4~7)을 가리키면 그 종만 경고 후 배치하지 않습니다(렌더 스플랫을 쓸 때는 기존대로 규칙이 거르지 않음). 마스크 규격: `load_image_rgba8`이 읽는 8비트 이미지, 값 = 바이트/255(감마 변환 없음), 좌표는 스플랫과 같고(픽셀 (0, 0) = 로컬 (0, 0), 열 +X, 행 +Z) 해상도·종횡비 자유, 최근접 샘플(`floor(u·폭)`). CPU 산란에만 쓰고 GPU에 올리지 않아 VRAM을 쓰지 않습니다(산란 중 `폭·높이·4바이트` CPU 메모리). `respect_holes`(기본 `false`)를 켜면 렌더러와 같은 규칙으로 센 유효 hole 앞 8개(`cut_collider`와 무관) 안(`min <= p < max`)에는 인스턴스를 두지 않습니다. 격자 셀마다 난수를 고정 개수 뽑으므로 hole 밖 인스턴스는 꺼진 때와 같습니다(최대 인스턴스 솎기 전 기준). 기본이 꺼짐이라 기존 씬 배치는 바뀌지 않습니다. 마스크 경로·파일 내용이나(켰을 때) hole이 바뀌면 다시 산란합니다.
- **종 재질 부분 덮어쓰기** (`FoliageSpecies.part_materials`): `[{ "part": "leaf", "material": "leaf_sss.yun.mat.json" }]`처럼 메시 일부(줄기·잎)에만 `.yun.mat.json`을 덧씌웁니다. `part`는 glTF 재질 이름, glTF 메시 이름, 또는 `#<부분 번호>`(파일 순서, 0부터)와 맞춥니다. 종 전체 `material`을 먼저 적용하고 그 위에 목록 순서대로 적용하며, LOD0·LOD1(임포스터 포함) 모두에 적용됩니다. 어느 부분과도 맞지 않는 항목은 경고합니다. 앞 16개만 씁니다. 비워 두면 기존과 같습니다. 게임 쪽은 반투과를 COLOR_0.a 로 우회하던 잎 재질을 `"part": "<잎 재질 이름>"`으로 따로 주면 됩니다.
- **감기를 믿을 수 없는 잎의 법선** (ECR-G12): 저작 법선이 면과 어긋나 `normals_match_winding`이 거짓인 잎(예: 수관 구형 법선)은 양면 모두 저작 법선으로 그립니다. 이때 법선이 카메라 반대쪽을 향하는 픽셀(아래에서 본 야자 잎)은 법선을 시선 평면에 대해 거울 반사해 보이는 쪽을 향하게 합니다. N·V = 0에서 연속이고, 이미 카메라 쪽을 향하는 법선은 그대로입니다. 이전에는 보이지 않는 면 기준으로 셰이딩되어 잎이 푸른 유리처럼 보였습니다. 감기를 믿을 수 있는 잎은 이전처럼 뒷면에서 법선을 뒤집습니다.
- **종 메시 파일 전체 사용**: 종 `mesh`/`lod1_mesh` 파일의 모든 메시 배치(glTF 노드 변환 포함, 파일 순서)를 한 종으로 합칩니다(이전에는 첫 메시만, 노드 변환 없이). 노드가 하나이고 변환이 없으면 이전과 같습니다. 거울(음수 행렬식) 변환은 감기 순서·탄젠트 방향을 뒤집고, 색 없는 메시는 다른 메시에 COLOR_0 이 있으면 바람 가중치 0(A=1)으로 채웁니다. 경계·임포스터도 합친 메시 기준입니다. 게임 쪽은 변형마다 나누던 줄기·잎 메시를 한 파일로 두어도 되며, 루트 노드에 변환(축 변환·크기)이 있던 파일은 이제 그 변환이 적용되므로 확인이 필요합니다.
- **외부 스캔 식생 가져오기**: 사진 스캔 glTF는 `COLOR_0`에 AO·변이색을 싣는 경우가 많은데 식생은 이를 바람 가중치(R 가지, G 잎 떨림, B 위상, A 두께)로 읽습니다. `asset.import`의 `process.vertex_colors`(`drop`/`wind_tree`/`wind_plant`)로 바꾸고, 잎 카드 솎기·별도 알파 맵·BLEND→MASK도 같은 `process`로 처리합니다(문서 05 §2.2 "모델 가공"). 가공된 `<이름>.processed.glb`를 종 `mesh`/`lod1_mesh`로 씁니다.
- **식생 자리 직접 지정** (`FoliageSpecies.placements`, `placements_on_terrain`): 종마다 `[{ "position": [x, y, z], "yaw_deg": 0, "scale": 1 }]` 목록을 주면 그 자리에 그대로 인스턴스를 둡니다. x·z는 `area_min`과 같은 지형 로컬 미터, y는 `placements_on_terrain`(기본 `true`)이면 지형 표면 위 높이, `false`이면 지형 엔티티 원점 기준 높이입니다. 산포 규칙(높이·경사·스플랫·hole·area)과 `max_instances` 솎기를 받지 않으며, 산포는 `max_instances − 자리 수`로 솎습니다. `density_per_m2: 0`이면 자리만 둡니다. 종당 최대 65,536개(`ecs::kMaxFoliagePlacements`, 넘으면 경고 후 앞부분만), 위치·각도·크기가 유한하지 않거나 `scale <= 0`인 항목은 건너뜁니다. 바람 위상용 난수는 (seed, 종, 순번) 해시라 결정적입니다. 장면 JSON이나 MCP `scene.patch`(예: `{"op":"add","path":"/entities/<i>/components/FoliageField/species/0/placements/-","value":{...}}`)로 바꾸면 식생을 다시 만듭니다. 게임 쪽은 엔진 산포를 흉내 내던 마스크 칠하기 대신 레이아웃의 나무 자리·yaw·크기를 그대로 넣으면 됩니다.
- **임포스터 그림자** (`FoliageSpecies.cast_shadows`): 그림자를 드리우는 종은 이제 임포스터 거리에서도 CSM 그림자를 드리웁니다(이전에는 LOD0/1 범위만). LOD1 메시 캐스터는 `impostor_distance_m`까지, 임포스터 캐스터는 그 앞 `fade_width_m` 띠부터 그리며 둘은 같은 디더로 서로를 채워 전환 거리에서 그림자가 튀지 않습니다. 임포스터 캐스터는 태양을 향한 빌보드(같은 8×8 아틀라스, 3칸 가중 알파)이고, 같은 나무의 카메라 임포스터가 자기 그림자 평면에 반으로 잘리지 않게 빛 반대쪽으로 밀어 둡니다. 미는 거리는 나무 밑동 위 높이에 비례합니다(경계 중심 높이에서 반지름의 0.6배, 밑동에서 0). 그래서 캐스터가 나무가 선 지면 아래로 들어가지 않고, 낮은 태양에서도 줄기 바로 밑부터 그림자가 이어집니다(ECR-G11, 이전에는 일정 거리를 밀어 밑동 근처 몇십 cm~1 m가 빠졌음). 지면에 투영된 그림자 모양은 그대로입니다. 비용: 종·캐스케이드마다 간접 드로 1개. 게임 쪽은 나무 임포스터를 그림자 때문에 멀리 밀어 둘 필요가 없습니다.
- **먼 캐스케이드 임포스터 캐스터** (`FoliageField.shadow_mesh_cascades`, 0~4, 기본 4): 가까운 캐스케이드부터 이 수만큼만 LOD1 메시 캐스터를 그립니다. 그 뒤 캐스케이드에서는 임포스터가 있는 종의 모든 캐스터(거리 0부터, LOD 페이드 없이)를 그 종의 임포스터 캐스터로 그립니다. 임포스터가 없는 종은 그대로 메시입니다. 기본 4는 이전 동작과 비트 동일합니다. 해가 낮으면 캐스케이드마다 빛 방향으로 긴 영역의 나무가 모두 캐스터가 되어 LOD1 메시 정점 비용이 커지는데, 0으로 두면 이 비용이 빠집니다(경로 D7: 식생 그림자 4패스 5.35 → 약 3.2 ms, FLIP 0.01). 근접 나무 그림자가 빛을 향한 빌보드 한 장의 실루엣이 되므로, 해가 높고 나무가 카메라 옆에 있는 장면은 1~2를 씁니다. 컬링 셰이더(`cs_cull_shadow`)와 CPU 드로 준비(`prepare_frame`)가 같은 규칙을 씁니다.
- **Pivot Painter 계층 바람** (`FoliageSpecies.pivot_wind`, 기본 `false`, 스테이지 2.5 묶음4): 메시를 불러올 때 피벗을 자동으로 굽습니다(`render::foliage::bake_pivots`, 에셋 변경 없음). 붙은 정점을 용접해 연결 조각(섬)으로 나누고, 수직축 근처에서 지면까지 내려가거나 키의 30% 넘게 뻗은 조각을 줄기로 봅니다. 나머지 조각마다 부착점(줄기 축에 가장 가까운 정점), 축(부착점 → 무게중심), 길이, 부모(그 조각에 닿는 1.5배 넘게 큰 조각 또는 줄기)를 찾아 원소 32바이트로 저장합니다. 정점 셰이더는 자식부터 부모 쪽으로 원소 사슬을 따라 각 조각을 자기 부착점 둘레로 돌리고(가지 굽힘, 잎 원소는 굽힘 + 자기 축 비틀기), 마지막으로 줄기 굽힘을 길이를 지키게(원래 길이로 다시 맞춰) 더합니다. 회전만 쓰므로 조각이 늘어나거나 떨어지지 않습니다(평행 이동 가중치 방식은 카드 모서리 길이가 최대 21% 늘어남). 사슬은 정점당 4단계(`kMaxFoliagePivotDepth`)까지 따라가며, 더 깊은 잔가지는 4번째 조상에 붙어 함께 움직입니다. 조각이 둘 미만인 메시는 원소 없이 기존 COLOR_0 가중치 바람을 씁니다. 세기는 기존 `branch_flutter`(가지)·`leaf_jitter`(잎)·`trunk_sway`(줄기)를 그대로 씁니다. 불러오기 로그 `Foliage pivots <메시>: N elements (L leaves, max depth D), T of V vertices on the trunk`로 결과를 확인합니다. 컬링 경계는 회전 상한으로 넓힙니다. `false`이면 이전과 비트 동일합니다.
  - **접점 피벗** (항목 191): 조각의 피벗은 이제 "줄기 축에 가장 가까운 정점"이 아니라 더 큰 조각(1.5배 넘게 큰 조각 또는 줄기)과 맞닿는 정점입니다. 크기 등급별 격자에서 더 큰 조각의 정점과 긴 조각의 모서리 표본을 모아, 거리 min(1.5셀, 조각 크기의 절반) 안에서 가장 가까운 점을 고릅니다(셀 = max(키의 2%, 크기/512)). 찾지 못하면 이전 부착점 둘레 1.5셀에서 다시 찾고, 그래도 없으면 이전 부착점을 씁니다. 줄기 쪽을 향해 안으로 자란 잎이 잎 끝을 축으로 돌아 가지에서 떨어져 보이던 문제(경로 D fir_b 원소의 25%)가 사라집니다. 로그 `… N pivot at their contact, M moved > 1/4 size off the trunk-axis vertex`로 확인합니다.
  - **계층 모션** (`WindSettings.hierarchy_motion`, 기본 `true`): 피벗 원소가 있는 종의 각도 범위를 줄기 1~3°(인스턴스 변이), 가지 5~10°·1~2 Hz, 잎 15~30°·4~8 Hz(원소·인스턴스마다 위상·주기 변이)로 바꿉니다. 각도는 `branch_flutter`·`leaf_jitter`·세기 응답 s/(1+0.3·max(s−1,0))에 비례하며, 날씨 상한(세기 1.9배)에서도 회전이 커지기만 할 뿐 조각이 떨어지지 않습니다. 돌풍은 바람 방향으로 이동하는 사인 전선(파장 max(0.5·`turbulence`, 1) m)이 원소 피벗 위치마다 세기를 ±50% 바꿉니다. 컬링 여유는 굽기에서 구한 도달 거리로 잡습니다: 정점이 따르는 사슬(4단계)의 가지 피벗까지 거리 합의 최댓값 × 10°, 잎 정점과 자기 피벗 거리의 최댓값 × 45°(굽힘 30° + 비틀기 15°)에 돌풍 1.5배·합성 여유 1.25배를 곱합니다(`FoliagePivots::branch_reach`·`leaf_reach`). 나무 지름 × 각도로 잡으면 여유가 커져 Hi-Z 가림 컬링이 줄고 경로 D에서 약 +0.8 ms가 들었습니다. 잎 뿌리(피벗)는 부모 회전만 받아 가중치 0, 잎 끝은 자기 회전까지 받아 가중치 1입니다. 피벗 원소가 없는 종(COLOR_0 가중치 바람)은 원소에 속한 정점의 잎 가중치(G)에 피벗에서 끝까지의 거리 비율을 곱해 뿌리 0 → 끝 1로 둡니다(`YR_LEAF_ROOT_WEIGHT=0`으로 끔). `false`이면 이전 각도 식 그대로입니다.
  - **애니메이션 법선** (`WindSettings.animated_normals`, 기본 `true`): 피벗 회전을 법선에도 적용해 흔들리는 잎의 하이라이트가 따라 움직입니다. 그림자 패스는 법선이 없어 영향이 없습니다. 이전 프레임 바람으로 속도 버퍼를 쓰는 기존 규칙은 그대로라 TAA 잔상이 없습니다.
  - **바람 계층 디버그 뷰** (`WindSettings.debug_view`, 0 끔 / 1 계층 / 2 가중치): G-Buffer 알베도를 평면색으로 바꿉니다. 1은 줄기 회색, 가지 깊이별 빨강·주황·노랑·보라, 잎은 뿌리 검은 녹색 → 끝 밝은 녹색(가중치), 2는 가중치 파랑(0) → 빨강(1)입니다. 잎 뿌리가 가지 끝 색과 맞닿는지 근접 캡처(`render.capture_aov`)로 확인합니다. 피벗이 없는 종은 1에서 회색, 2에서 COLOR_0(R 가지, G 잎)를 보입니다. `scene.patch`로 바로 바꿉니다.
- **비탈 접지** (`FoliageSpecies.ground_radius_m`·`sink_m`, 기본 0, 3단계 S3): 흩뿌린 인스턴스의 밑면을 피벗 높이 대신 "발자국 원(반지름 `ground_radius_m` × 인스턴스 배율) 둘레 8점과 중심 중 가장 낮은 지형 높이"에 두고, 거기서 `sink_m` × 배율만큼 더 묻습니다. 가파른 비탈에 놓인 바위·그루터기의 아래쪽 면이 뜨지 않게 하는 용도입니다. 배치 규칙(높이·경사·스플랫)과 후보 순서는 그대로이고 높이만 바뀝니다. 명시 배치(`placements`)에는 적용하지 않습니다. 둘 다 0이면 이전과 비트 동일합니다.
- **종별 흩뿌림 영역** (`FoliageSpecies.area_min`·`area_max`, 기본 둘 다 0 = 필드 영역, 3단계 S3): 지형 로컬 XZ 사각형으로 그 종의 흩뿌림만 제한합니다(필드 `area_min/max` 안으로 잘림). 수십 m에서 컬링되는 꽃·풀 같은 작은 종을 걷는 곳 근처에만 두어, 모든 종이 함께 쓰는 `max_instances` 예산이 지형 전체의 작은 풀에 쓰여 나무·바위까지 균일하게 솎이는 일을 막습니다. 둘이 같으면 이전과 비트 동일합니다.
- **원경 바람(WPO) 끄기**: 임포스터가 있는 종은 LOD1 → 임포스터 교차 페이드가 시작되는 거리(`impostor_distance_m − fade_width_m`)에서 바람 변위가 0이 되도록, 그 앞 구간(LOD1 범위의 마지막 40%, 최소 그 거리의 1/4)에서 smoothstep으로 줄입니다(`render::foliage::wind_lod_band`). 교차 페이드가 LOD1보다 앞에서 시작하는 종(예: 임포스터 14 m, `fade_width_m` 8 m인 관목은 6 m)은 그 거리부터 정지하므로, 흔들리는 범위를 넓히려면 `fade_width_m`을 줄입니다. 임포스터는 정지 아틀라스라 흔들리던 LOD1이 임포스터로 바뀔 때 튀던 문제가 없어집니다. 모든 종(평행 이동 바람 포함)에 적용되며, 바람을 끈 장면은 비트 동일합니다. 그림자 캐스터도 같은 페이드를 씁니다.
- **밀도 예산 경고** (`max_instances`): 산포는 `density_per_m2 × 면적`이 `4 × max_instances`를 넘는 종의 격자를 거칠게 만들고, 그 뒤 모든 종을 함께 `max_instances`까지 균일하게 솎습니다. 종의 남은 비율이 99.5% 미만이면 빌드당 한 번 경고합니다. 예: `FoliageField species 0 (plant.gltf): density_per_m2 0.5 cut to 12% by max_instances 1000 (1000 of ~8192 scattered instances); raise max_instances or lower density_per_m2.` `scatter_foliage`의 `ScatterResult.budget`(종별 `requested`·`kept`, 직접 지정 자리는 제외)과 `render.profile_frame`의 `foliage.density_cut_species`(깎인 종 수)·`min_density_kept`(가장 많이 깎인 종의 남은 비율)로도 볼 수 있습니다. 이전에는 아무 말 없이 성기게 그려졌습니다.
- **GPU 풀** (`GrassField`, 첫 `Terrain` 엔티티에 붙임, 스테이지 2.5): `FoliageField`(CPU 산란 + GPU 컬링 메시)와 별개로, 짧은 풀 가닥을 매 프레임 GPU에서 만들고 그립니다. 메시·텍스처 에셋이 없습니다.
  - **배치** (`grass_generate`, 컴퓨트 8×8): 카메라 주변 `radius_m` 안을 월드 고정 지터 격자(간격 `1/sqrt(density_per_m2)`, 축당 최대 2048칸)로 훑습니다. 칸마다 결정적 난수로 거리 솎기(`lod_distance_m` 안 1 → `radius_m`에서 `far_keep`, 솎인 만큼 폭을 최대 4배까지 넓힘), 높이 범위(`min/max_altitude_m`), 경사(`min_normal_y`), 스플랫 레이어별 밀도(`layer_density[8]`, `Terrain.splatmaps` 가중 합), 패치 노이즈(`patch_size_m`·`patch_coverage`, 1 미만이면 맨땅 패치), 절두체를 통과한 칸에만 가닥을 둡니다. 카메라가 움직여도 같은 칸은 같은 가닥입니다.
  - **2단계 노이즈 Clumping**: 패치(저주파 값 노이즈 2옥타브)가 덮임과 키를, Voronoi 덩어리(`clump_size_m`·`clump_strength`)가 덩어리 안 공통 키·색과 중심 반대쪽으로 눕는 기울기·방향을 줍니다.
  - **지면 색·노멀 상속**: 뿌리 자리의 지형 노멀과 저주파 지면색(레이어 타일 평균 × 스플랫, 매크로 알베도가 있으면 `macro_tint_strength`만큼 매크로 쪽)을 가닥에 담습니다. 셰이딩은 아래쪽 `ground_blend`(가닥 높이 비율)를 지면색으로, 뿌리 AO(`root_ao`)를 알베도 A(재질 AO)에 넣고, 노멀을 지면 노멀 쪽으로 기울여 지형과 이음새 없이 섞습니다. 먼 가닥은 지면색 쪽으로 더 섞여(`radius_m` 근처) 끝단이 지형에 녹습니다.
  - **가닥 모양**: 정점 셰이더가 `SV_VertexID`로 3차 베지어 가닥을 만듭니다(근경 7마디 15정점, `lod_distance_m` 밖 3마디 7정점, 불투명·알파 테스트 없음). 기울기는 각도(최대 약 83°)로 다루고 곡선 길이를 키에 맞게 다시 맞춰, 바람·밟힘에 눕혀도 늘어나지 않습니다. 간접 드로 2개(`DrawIndexedIndirect`), 상한 `max_blades`(근경 1/4).
  - **바람**: 첫 `WindSettings`의 돌풍장(식생과 같은 월드 노이즈)이 뿌리 위치마다 물결(swell)을, 가닥 위상이 떨림을 줍니다. `wind_response`가 세기입니다. 이전 프레임 바람으로 속도 버퍼도 씁니다(TAA 잔상 없음).
  - **인터랙션 RT** (`grass_interaction`): 256² RGBA16F 탑다운 텍스처(텍셀 0.125 m, 카메라를 따라 토로이달 주소)에 `CharacterController` 등 상호작용체(`WindSettings.interaction_radius_m`·`interaction_strength`)가 바깥 방향 밀림을 기록하고, `recover_time_s` 시정수로 지수 복원합니다. 지나간 자리에 눌린 자국이 남았다가 서서히 일어섭니다.
  - **비용·보고**: 경로 D9(1080p, 가닥 약 9.5만)에서 세 패스 합 약 0.4 ms. `render.profile_frame`의 `grass`(`near_blades`·`far_blades`·`dropped`·`grid_cells`)로 보입니다. 그림자를 드리우지 않습니다(받기만 함). `visible: false`이거나 컴포넌트가 없으면 패스를 돌리지 않아 이전과 비트 동일합니다.
  - **바이옴 룩 (Phase H-b)**: 같은 셰이더로 모든 바이옴을 냅니다. 모양은 `width_m`·`min/max_height_m`·`tip_taper`·`bend`·`rest_lean`·`clump_tightness`, 색은 `root_color`(+`root_ground_inherit`, 1 = 지형 색)→`base_color`→`tip_color` 3단, `macro_color`·`macro_strength`·`macro_scale_m`(큰 얼룩), `backlight`·`backlight_color`(역광 투과)입니다. 기본값은 이전 출력과 비트 동일합니다. 프리셋은 `samples/grass/biomes/*.yun.grass.json`(스키마 `schemas/yun.grass.schema.json`), 적용은 `grass.set` 또는 오버레이(F1)의 Biome Grass 패널입니다.
- **렌즈 물방울** (`PostProcessVolume.lens_droplets_*`, Phase H-b, 기본 꺼짐): 시뮬레이션 스텝마다 `ecs::advance_lens`가 날씨 비 가중치 × 카메라 피치 노출(아래 0.1, 수평 약 0.6, 위 1) × (1 − 실내 차폐)로 젖음을 구합니다. 실내 차폐는 카메라에서 위로 쏘는 물리 광선 5개(약 10 Hz)이며 물리가 꺼져 있으면 0(야외)입니다. `camera.splash`가 물보라·먼지를 더하고, `lens_droplets_evaporation_s` 동안 마릅니다. 상태는 저장하지 않습니다.
- **잎 알파 테스트**: 메시 잎은 TAA가 켜져 있으면 밉 0에서 알파를 컷오프 둘레 1픽셀 경사로 날카롭게 만들어 프레임마다 도는 노이즈와 비교하고(G-Buffer에 MSAA가 없어 TAA로 푸는 알파 투 커버리지), 밉 1부터는 필터된 알파 자체(텍셀 발자국의 덮인 비율)를 노이즈와 비교합니다. 밉은 비등방 필터의 짧은 축이 아니라 긴 축 기준이라 비스듬한 카드도 같습니다. 그래서 예전 ±0.25 해시처럼 원거리 가는 잎이 사라지거나 절반으로 줄지 않습니다. 로더 밉(`generate_mip_chain`)은 Castaño 재스케일이 목표 커버리지의 절반 오차 안에 못 드는 거의 균일한 레벨을 박스 필터 그대로 둡니다(어떤 임계값도 0 또는 100%만 줄 수 있는 레벨). 재스케일은 올리기만 합니다: 박스 필터가 촘촘한 잎(야자 소엽 80%)의 틈을 메워 컷오프를 더 많이 통과하는 레벨을 낮추면 알파가 덮인 비율이 아니게 되어 노이즈 테스트가 잎 몸통의 절반을 버렸습니다(ECR-G13, 점묘식 유리). 그런 레벨은 박스 알파(덮인 비율)로 두고, 고정 컷오프 쪽(그림자 등)은 원경에서 틈이 메워진 꽉 찬 잎으로 봅니다. TAA가 없으면(카메라·그림자) 고정 컷오프 그대로입니다. 임포스터 아틀라스는 알파 가중 박스 밉이라 밉 0의 컷오프 0.5에서 밉 2까지 균일 노이즈 임계로 넘어가고, 베이크도 같은 커버리지 규칙(고정 디더)으로 가는 잎을 남겨 멀리서도 메시와 비슷한 수관 밀도를 보입니다. 게임 쪽은 해시 때문에 낮춰 둔 잎 `alpha_cutoff`를 0.5로 되돌리는 것을 권하고, 성김 때문에 멀리 밀어 둔 나무 임포스터 거리도 당겨 볼 수 있습니다. **컷아웃 가장자리 처리** (항목 191): 알파 테스트·블렌드 재질(glTF MASK/BLEND 또는 `.yun.mat.json` `alpha_mode`)의 기본색 텍스처 중, 알파가 거의 0/1인 sRGB 컷아웃 텍스처에만 적용합니다. OPAQUE 재질은 알파 0 아래의 RGB가 그대로 보이므로 손대지 않습니다. 같은 이미지라도 두 용도는 텍스처 캐시에서 따로 둡니다. 지형, 오프라인 도구(BC 인코딩·VT·HLOD)의 `generate_mip_chain(base, srgb)`는 이전과 같습니다. ① 밉을 만들기 전에 알파가 컷오프 미만인 텍셀의 RGB를 가까운 잎 색으로 채웁니다(push-pull 확장, 알파는 그대로). 검은 배경과 섞인 박스 밉이 잎 가장자리에 어두운 테두리(Dark Halo)를 만들던 문제가 없어집니다. ② 밉 1~3에서 덮인 텍셀이 하나라도 있는 발자국은 알파를 최소 0.5로 둡니다(가는 잎자루·잔가지 보존). Castaño 재스케일만으로는 가는 줄기의 남는 비율이 밉 2~4에서 18~60%였습니다. G-Buffer에 MSAA가 없어 A2C 대신 이 레벨별 바닥값을 씁니다(불러올 때만 비용, 실행 비용 0). 환경 변수 `YR_CUTOUT_DILATE=0`, `YR_THIN_COVERAGE=0`(또는 적용 밉 수 0~9)으로 끕니다(`asset::set_mip_chain_defaults`).
- **런타임** (`runtime_terrain.cpp`): 첫 `Terrain` 엔티티를 렌더합니다(두 번째부터는 엔티티 이름·id를 담은 경고를 엔티티마다 한 번 남기고 무시합니다). 하이트맵을 미터로 변환해 R32F로 올리고, 레이어 텍스처는 크기가 달라도 되며(모두 그중 가장 큰 변의 정사각으로 쌍선형 리샘플, 이미 그 크기인 텍스처는 그대로) 빈 슬롯은 기본값(알베도 회색, 노멀 (128,128,255), ORM (255,230,0))으로 채워 밉 체인과 함께 `Texture2DArray` 3종(albedo+height(A) sRGB, normal, ORM)으로 구성합니다. GPU 자산은 엔티티·경로 시그니처나 읽는 파일의 내용 도장(수정 시각·크기, 최대 1초에 한 번 stat)이 바뀔 때만 다시 만들고, 머티리얼 스칼라는 매 프레임 반영합니다. 식생(`FoliageField`)도 같은 규칙으로 하이트맵·스플랫/마스크 파일 내용이 바뀌면 다시 산란합니다.
- **물리**: `generate_collider`이면 같은 하이트맵 로더(`detail::load_terrain_heights`)를 쓰는 `PhysicsWorld::set_heightfield_provider`로 정적 Jolt `HeightFieldShape`(user_data = 엔티티 id, `friction`, `layer`)를 자동 생성하며, `ctx.raycast`와 물리 쿼리가 렌더와 같은 표면을 봅니다. 입력이 바뀌면 재생성, 컴포넌트 제거 시 바디를 제거합니다. 씬 전환(항목 236)은 로딩 워커에서 `cook_heightfield`·`cook_mesh_colliders`로 모양을 미리 구워 소스의 `cooked`에 싣고, 물리 월드는 콜라이더 구멍이 같을 때 그대로 씁니다.

## 5. 수면 컴포넌트 (`WaterSurface`, ECR-G05/G06)
- `WaterSurface`는 `sea_level_y` 높이의 무한 바다입니다. 카메라 중심 지오메트리 클립맵(`clipmap_levels`·`clipmap_cell_m`, 지형 클립맵 수학 재사용)으로 그리며, 가장 바깥 레벨 가장자리는 수평선까지 평평한 스커트로 늘립니다. `Transform`은 엔티티 존재용이며 수평 위치는 무시합니다.
- 여러 수체(바다 + 호수·웅덩이): `visible`인 `WaterSurface`를 최대 8개(`render::kMaxWaterBodies`, 넘으면 경고 1회 후 무시) 동시에 각자의 `sea_level_y`·파도·흡수·산란·포말·반사·코스틱스 파라미터로 그립니다.
  - 범위: `radius_m`(> 0)이면 엔티티 월드 XZ 위치(Transform, 부모 포함) 중심의 원판, `bounds_xz`(월드 XZ `[min x, min z, max x, max z]`)이면 사각형, 둘 다 주면 교집합입니다. 둘 다 없으면(기본) 무한 바다입니다. 클립맵 정점을 범위 안으로 클램프해 범위만 덮고(밖 패치는 그리지 않음), 가장자리 `edge_softness_m`(기본 1 m) 동안 수면이 굴절 없는 장면 색으로 부드럽게 사라집니다.
  - 순서: 무한 바다 먼저, 그다음 범위 수체(각각 엔티티 순서). 수체마다 깊이·장면 색 스냅샷을 다시 떠서 앞에 그린 수면을 굴절로 봅니다.
  - 코스틱스: `caustics_*`·`absorption_rgb`가 수체별입니다. 디퍼드 조명이 픽셀 위 가장 가까운 수면(범위 안, 가장자리 페이드 적용)의 값으로 계산합니다. FFT 코스틱스 텍스처는 첫 수체만 쓰고, 다른 FFT 수체는 같은 파라미터의 Gerstner 근사 패턴을 씁니다.
  - 첫 수체(첫 무한 바다, 없으면 첫 범위 수체)만 지형·메시 젖은 해안선과 `shore_foam_mask`를 구동합니다(다른 수체의 마스크는 경고 1회 후 무시). FFT 수체는 수체마다 FFT 텍스처(~10 MB)를 따로 만듭니다.
  - 게임 쪽 사용 예(산정 원형 호수): 호수 엔티티 `Transform.position`을 호수 중심에 두고 `"WaterSurface": { "sea_level_y": 128.5, "radius_m": 20, "edge_softness_m": 2, "wave_height_m": 0.05, "wave_length_m": 3, "absorption_rgb": [0.9, 0.12, 0.35], "caustics_intensity": 0.5 }`. 바다 엔티티는 그대로 둡니다. 숨겨 둔 호수 엔티티는 `visible: true`로 켜고 메시 호수를 빼면 됩니다.
- 파도: `wave_mode` `"gerstner"`(8파, `wave_height_m`=유의파고 Hs, `wave_length_m`=지배 파장, `wind_dir_deg`/`wind_spread`/`wave_seed`로 결정적 생성, Σ(Q·k·A) ≤ 1로 클램프해 루프 없음) 또는 `"fft"`(256² Radix-2 Compute FFT 3캐스케이드). 셰이더는 `sample_waves()`만 부르므로 모드를 바꿔도 PSO와 디스크립터 레이아웃은 같습니다. 모든 각진동수는 2π/240 s의 정수배로 양자화해 파도 시계를 240 s로 감아도 끊김이 없습니다.
- 광학: 불투명 깊이 스냅샷으로 복원한 바닥까지의 수직 수심과 시선 경로로 Beer-Lambert 흡수(`absorption_rgb`, 경로 상한 `max_depth_m`)와 내부 산란(`scatter_color`·`scatter_strength`)을 계산합니다. 굴절 UV 오프셋 상한(1.5 m)은 흡수 경로 상한과 분리돼 있습니다. `edge_fade_m`은 해안선 알파 페이드입니다.
- 포말: 해안 포말(`shore_foam_depth_m`·`shore_foam_intensity`)은 지배 swell 위상 `shore_phase`에 동기된 도달선(빠른 밀려옴·느린 빠짐)을 따르고, 파고 포말은 해석 Jacobian이 `crest_foam_threshold`(+0.5 소프트 대역) 아래일 때 생깁니다. `foam_texture`·`detail_normal_texture`는 선택이며 없으면 절차적 노이즈를 씁니다.
- 해안 포말 마스크: `shore_foam_mask`(선택, RGBA8)의 R(선형 0~1)이 해안 포말 강도를 월드 XZ별로 곱합니다. UV는 첫 Terrain의 `Terrain.splatmaps`·`FoliageField.placement_masks`와 같습니다(u = (x − Terrain 원점 x) / ((heightmap_width − 1) × sample_spacing_m), v는 z·heightmap_height로 같은 식, 범위 밖은 가장자리 값). 파고 포말은 곱하지 않습니다. Terrain이 없으면 경고 한 번 뒤 무시하고, 비어 있으면 셰이더가 마스크를 읽지 않아 이전과 비트 동일합니다. 포말은 장면 깊이만 보므로 수면을 뚫는 메시(기둥·부두·바위) 둘레에도 생깁니다. 그런 곳과 포말 텍스처가 이미 있는 해변은 마스크를 0으로 칠하고, 지형 해안은 1로 칠해 `shore_foam_intensity`를 높입니다.
- 깊이: 물 패스는 직전 `depth`를 D32 스냅샷으로 복사해 읽고, 실제 `depth`에 수면 깊이를 기록합니다. 그래서 뒤에 지형이 없는 수평선 바다도 `sky_atmosphere`·`volumetric_fog`·`taa`에서 보존됩니다. 깊이 비교는 항상 `depth.slang`의 `depth_closer`/`is_far_depth`/`linearize_scene_depth`를 써 표준 Z와 Reversed-Z에서 동일하게 동작합니다.
- 반사(G06): `reflection_mode`(기본 `"ssr"`)와 반사 배율 `reflection_strength`.
  - `"ssr"`: 화면 공간 레이마치. 미스·화면 밖은 IBL prefilter(없으면 해석 하늘)로 폴백합니다.
    - `ssr_max_distance_m`(m, 기본 0 = 카메라 far의 1/4): 반사 광선이 화면 공간에서 행진하는 최대 길이입니다. 단계 수(48)는 그대로이므로 늘리면 단계 간격이 커집니다. 넓은 호수에서 건너편 산기슭이 far/4보다 멀면 반사 광선이 닿지 못해 하늘이 비치던 것을 이 값으로 늘려 비춥니다(경로 D8: 4000 m, 호수 건너편 산 반사). 0이면 이전과 비트 단위로 같습니다.
  - `"ibl"`: IBL prefilter만 씁니다.
  - `"planar"`(잔잔한 호수·웅덩이용): 픽셀 투영 평면 반사(Cichocki 2017 단순화). 수면 위 불투명 픽셀을 `sea_level_y` 평면에 대칭시켜 화면에 투영하고, 같은 픽셀에 여러 점이 오면 카메라에 가장 가까운 점이 이깁니다(`R32_UINT` 키의 `InterlockedMin`). Compute 3패스(`pbr_water_planar_clear`/`_project`/`_resolve`) 뒤 수면 셰이더가 결과를 읽습니다. 잔잔한 물에서는 정확한 거울상이고 파도 노멀은 시차만큼 조회 위치를 밉니다. 아무 점도 오지 않은 픽셀(하늘, 화면 밖 물체)은 IBL로 폴백합니다. 미러 카메라로 장면을 다시 그리는 방식이 아니므로 화면 밖 물체는 비치지 않습니다. 카메라가 수면 아래면 SSR로 그립니다.
  - `"rt"`(상위 품질): SSR을 먼저 하고 SSR이 놓친 부분만 RT-GI TLAS를 트레이스하며, RT도 놓치면 IBL로 폴백합니다. 수면 그리기 직전 Compute 패스(`pbr_water_rt_trace`)가 픽셀마다 평면 교차 + 고정점 3회로 파도 변위를 되돌려 수면점·노멀을 복원하고 반사 광선 1개를 쏩니다(nvrhi의 TLAS 읽기 배리어가 compute/RT 스테이지만 덮어서 프래그먼트 셰이더 ray query 대신 compute를 씁니다). 히트 셰이딩은 RT-GI와 같습니다(그림자 광선 태양 + IBL 앰비언트 + 이미시브, 히트 노멀은 광선 반대 방향 근사). `--rt-gi`가 없으면 런타임이 가속 구조만 빌드하는 RT-GI(트레이스·디노이즈·합성 파이프라인 없음)를 수면이 `"rt"`일 때만 띄우고, 모드가 바뀌면 내립니다. RDG에서는 `deferred_lighting`이 `rt_accel_token`을 읽어 그 프레임 TLAS 빌드 뒤에 실행됩니다.
  - 한계: TLAS에는 메시만 들어가고 지형 클립맵은 없어서 화면 밖 지형(산)은 RT로도 비치지 않습니다(화면 안 지형은 SSR이 비춤). 씬 `render_graph` JSON을 쓰면 그 JSON의 `deferred_lighting`이 `rt_accel_token`을 읽어야 RT 반사가 같은 프레임 TLAS를 봅니다.
  - 폴백·비용: `"planar"`/`"rt"` 파이프라인은 처음 쓰는 프레임에 지연 컴파일되고, 실패하면 경고 1회 후 그 모드는 SSR로 그립니다. ray query 미지원 GPU이거나 RT 장면(메시)이 없으면 `"rt"`는 경고 1회 후 SSR입니다. 기본 `"ssr"`은 기존 셰이더·PSO 그대로입니다.
- 젖은 해안선(G06): 지형 G-Buffer가 같은 `shore_phase`로 `sea_level_y + wet_band_m + wet_runup_m·runup(φ)` 아래를 적셔 알베도를 `wet_darken`만큼 어둡게 하고 러프니스를 `wet_roughness_drop`만큼 0.06 쪽으로 낮춥니다(G-Buffer에 스페큘러 채널이 없어 F0는 0.04 고정). 수면이 없으면 지형 출력은 비트 단위로 같습니다. `caustics_*` 필드는 후속 코스틱스(W5)용으로 미리 정의돼 있습니다.
- FFT 백엔드: 초기 스펙트럼 h0(방향성 JONSWAP 형태, 피크 = 해상 상태의 지배 파장 λ, 캐스케이드 길이 4λ·4λ/7.3·4λ/7.3²)는 CPU에서 결정적으로 만들어 파라미터가 바뀔 때만 업로드하고, 매 프레임 Compute 3패스(h(k,t)·미분 스펙트럼 → 행/열 groupshared 역FFT → 부호 보정·resolve)가 `Dx,Dy,Dz,Dxz`/`dh/dx,dh/dz,Dxx,Dzz` 배열을 갱신합니다. 스펙트럼 크기는 해상 상태의 Hs로 정규화합니다. 법선은 기울기 텍스처, 파고 포말 마스크는 수평 변위의 Jacobian(`choppiness` = λ)에서 나옵니다.
- 먼바다 옵션(모두 옵트인, 기본값이면 이전과 같은 출력):
  - `wave_spectrum`(기본 `"manual"`): 해상 상태(지배 파장·Hs)를 정하는 방법. `"manual"`은 이전과 같이 `wave_length_m`·`wave_height_m`을 그대로 쓰고 `wind_speed_mps`는 쓰지 않습니다. `"jonswap"`은 바람 세기 `wind_speed_mps`(U)와 취송 거리 `fetch_km`(F, 기본 100)로 Hasselmann 외(1973) 취송 제한 성장식을 씁니다: ω_p = 22·(g²/(U·F))^(1/3), Hs = 0.0016·√(gF/U²)·U²/g, 둘 다 완전 발달 해역(Pierson-Moskowitz: ω_p ≥ 0.855·g/U, Hs ≤ 0.21·U²/g)에서 멈춥니다. 예: U = 8 m/s, F = 100 km → λ ≈ 52 m, Hs ≈ 1.29 m. `"phillips"`는 Tessendorf의 Phillips 스펙트럼(L = U²/g, 피크 k = 1/(√2·L), L/1000 아래 잔물결 억제)과 완전 발달 Hs = 0.21·U²/g를 씁니다. 이때 `wave_length_m`·`wave_height_m`은 무시합니다. 해상 상태는 FFT 스펙트럼뿐 아니라 Gerstner 8파, 해안 swell 위상(해안 포말·젖은 모래), 코스틱스 근사에도 같이 쓰입니다(`render::water::sea_state`). 방향 분산은 두 스펙트럼 모두 `wind_spread`, 방향은 `wind_dir_deg`입니다.
  - `detiling`(0~1, 기본 0, FFT만): 캐스케이드 타일 반복을 깹니다. 캐스케이드마다 월드 공간 값 노이즈(타일 길이 × 1.37 규모)로 자기 자신을 23°/−31°/17° 회전한 사본과 섞고(축 정렬이 아닌 다른 격자라 합이 타일마다 반복되지 않음, 분산 보존 정규화, 사본의 변위·기울기 벡터와 Jacobian 텐서는 월드 축으로 되돌림), 진폭을 ±30% 바꿉니다. 파고 포말 문턱도 같은 노이즈로 ±0.35 흔들어 흰 물결이 구역마다 달라집니다. 정점·프래그먼트·RT 반사 복원이 모두 같은 `sample_waves()`를 쓰므로 일치합니다. 비용은 캐스케이드당 텍스처 2회 추가(정점·프래그먼트 각각).
  - `shallow_depth_m`(m, 기본 0 = 끔): 수심이 이 값보다 얕아지면 파도 변위·법선·Jacobian을 수심에 따라 줄입니다(smoothstep, 물가에서 진폭 10%). 정점 셰이더는 깊이 스냅샷으로 정점 아래 바닥을 찾고(화면 밖 정점은 가장 가까운 화면 가장자리 픽셀, 하늘·카메라 뒤는 감쇠 없음, 수면점 앞을 가린 물체 중 해수면 + `shallow_depth_m`보다 높은 것(바위·부두·캐릭터)은 무시, 낮은 해변은 물가로 봄), 프래그먼트는 픽셀 수심을 씁니다. 그 사이 쇄파대(수심 비율 0.5 부근)에서는 감쇠 전 Jacobian이 낮은 마루에 포말이 생겨 바깥 파고 포말과 안쪽 해안 포말(`shore_foam_*`) 사이를 잇습니다. RT 반사 복원 패스도 같은 감쇠를 씁니다.
  - `foam_decay_s`(s, 기본 0 = 끔, FFT만, 스테이지 2.5 묶음3): 부서진 마루의 파고 포말이 이 시간 동안 남았다가 사라집니다. FFT resolve 패스가 캐스케이드마다 Jacobian 최솟값을 기울기 텍스처의 빈 채널(`slope_div.y`)에 누적하고, 매 프레임 exp(−dt / `foam_decay_s`)만큼 1 쪽으로 되돌립니다. 수면 셰이더는 그 값으로 남은 포말을 만들고, 오래될수록 패턴이 깎여 듬성해집니다. 타일 공간에 쌓이므로 파도는 지나가도 포말 자리는 남습니다(실제 흰 물결 조각처럼). 스펙트럼이 바뀌거나 시계가 0.25 s 넘게 뛰면 초기화합니다. 0이면 이전과 비트 동일합니다.
  - `whitecaps_from_wind`(기본 false): 흰 물결 면적이 `wind_speed_mps`를 따릅니다. Monahan·O'Muircheartaigh(1980)의 면적 W = 3.84×10⁻⁶·U^3.41을 8 m/s 기준 비율로 바꾸고, 그 log2에 0.0625를 곱해 `crest_foam_threshold`를 옮깁니다(±0.4 클램프, 8 m/s에서 0). `crest_foam_threshold`는 8 m/s 바다 기준값으로 두면 됩니다. 계수는 `fft_ocean` 장면(JONSWAP, choppiness 0.8)의 문턱 스윕으로 맞췄습니다(13 m/s에서 약 5배 면적). 끄면 이전과 비트 동일합니다.
  - RT 반사 복원 패스(`"rt"`)도 `shallow_depth_m` 얕은 물 감쇠를 적용합니다(스테이지 2.5 묶음3부터).
  - 측정·전후 캡처와 JejuOlle 비교 절차: `docs/experiments/fft_ocean/REPORT.md`.
- 알려진 한계: 물은 속도 버퍼를 쓰지 않아 TAA가 바닥 속도로 재투영합니다. 카메라가 수면 아래일 때의 수중 표현은 범위 밖입니다. RT-GI `rt_composite`는 물 픽셀을 아직 제외하지 않습니다.

## 6. World Partition HLOD 오프라인 베이크 (`yunreal_cli hlod bake`, ECR-G09)

```powershell
yunreal_cli hlod bake --scene <scene.yun.scene.json> [--tile-size 64] [--max-atlas 4096] [--ratio 0.25]
                      [--masked-ratio 1.0]
```

- 씬에서 첫 `WorldPartition` 엔티티의 `cells_dir`·`Transform.position`(원점)을 읽고, `cells_dir`의 모든 `cell_<x>_<z>.yun.cell.json`을 좌표 순서로 굽습니다.
- 셀마다 보이는 `MeshRenderer`의 glTF 인스턴스를 월드 공간(부모 계층 포함)에서 원점을 뺀 좌표로 펼칩니다. 런타임이 프록시를 원점에 놓기 때문입니다. 서로 다른 (베이스 컬러 텍스처, `baseColorFactor`, 알파 컷오프) 조합마다 아틀라스 타일 하나를 만들고(팩터는 선형 공간에서 곱함), meshoptimizer로 용접·단순화합니다. 불투명 삼각형은 `--ratio`, 알파 테스트 삼각형은 `--masked-ratio`(기본 1 = 단순화 안 함)로 따로 줄입니다(오차 2%).
- 아틀라스(셀당 1장, 드로 1개): 텍스처마다 `kCellTiles`(3)×`tile` × `tile` 칸을 한 줄로 놓습니다. 줄 폭(텍스처 수×3×`tile`)이 `--max-atlas`를 넘으면 그 셀만 `tile`을 절반씩(최소 8) 줄이고 경고를 남깁니다(보고서 `warnings`, 셀별 `tile_size`, stderr). 기본값(64, 4096)이면 셀당 텍스처 21개까지 줄이지 않습니다. 칸에는 타일을 가로로 3번 반복하고 UV는 가운데 사본에 매핑합니다. 줄 높이가 타일 하나라서 V는 머티리얼 샘플러의 repeat가 타일 안에서 감고, 가로 여백은 8x 비등방 탭이 이웃 칸을 덜 읽게 합니다. 베이커가 밉 체인을 직접 씁니다. 레벨 L의 타일은 원본 텍스처의 런타임 밉(`generate_mip_chain`, Castaño 알파 보정 포함) 중 같은 화면 크기 레벨이고, 체인은 타일이 1텍셀인 레벨에서 끝납니다(max LOD). 그래서 원경 서브픽셀 잎·억새 카드가 원본과 같은 색·알파 커버리지를 읽습니다. 머티리얼 컷오프는 삼각형이 가장 많은 알파 텍스처의 값이고, 다른 알파 텍스처는 그 값으로 재매핑합니다.
- 산출물: `<cells_dir>/hlod/hlod_<x>_<z>.glb`(POSITION/NORMAL/TEXCOORD_0, 프리미티브·머티리얼 1개, 알파 원본이 있으면 MASK), 밉 체인을 한 장에 담은 `hlod_<x>_<z>.mips<N>.png`(`asset::pack_mip_strip`: 레벨 0 아래 줄에 레벨 1..을 나란히), 텍스처별 거칠기(G)·금속성(B) 상수를 같은 배치로 담은 `hlod_<x>_<z>_mr.mips1.png`(머티리얼 팩터는 1), 런타임이 읽는 `<cells_dir>/hlod.manifest.json`(`hlod_mesh`는 씬 기준 상대 경로).
- GLB 샘플러는 repeat 하나입니다(줄 배치가 V repeat에 의존하고, 런타임 머티리얼 샘플러도 repeat).
- 런타임: `hlod/hlod_*.glb` 모델이 자기 폴더에서 참조하는 `<stem>.mips<N>.png` 텍스처만 `asset::unpack_mip_strip`으로 미리 구운 N레벨 체인을 올립니다. 다른 모델의 텍스처는 이름과 상관없이 평소처럼 밉을 만들고, 스트립이 깨졌으면 경고 후 일반 텍스처로 올립니다. 그 밖의 텍스처·샘플러 경로와 셰이더는 그대로입니다.
- 금속성·거칠기 텍스처는 텍스처마다 한 번 평균을 냅니다. 읽을 수 없으면 팩터만 쓰고 경고를 남깁니다(베이크는 계속).
- 오류(아무것도 쓰지 않음): 셀 파일 없음, 보이는 메시가 없는 셀, 비유한 좌표·법선·UV, 베이스 컬러 텍스처가 없거나 읽을 수 없는 머티리얼, `procedural://` 메시, `--max-atlas`를 넘는 아틀라스, 씬 디렉터리 밖을 가리키는 `cells_dir`(절대 경로·`..` 포함), u32 인덱스나 GLB 32비트 길이를 넘는 병합 메시, 잘못된 옵션.
- 변환: 행렬식이 음수인(반사) 변환은 삼각형 감김 순서를 뒤집어 앞면을 유지하고, 행렬식이 0인(0 스케일) 인스턴스는 런타임에도 그려지지 않으므로 건너뜁니다.
- 쓰기: 모든 파일을 `<cells_dir>/hlod.tmp`에 쓴 뒤 기존 `hlod` 디렉터리와 통째로 교체하고 매니페스트를 마지막에 옮깁니다. 중간에 실패하면 임시 파일을 지우고 이전 `hlod` 디렉터리와 매니페스트를 그대로 둡니다. `hlod` 디렉터리는 베이커 전용이므로 다른 파일을 두지 마십시오.
- 같은 입력이면 바이트 단위로 같은 출력이 나옵니다(테스트: `tests/unit/runtime/test_runtime_hlod_bake.cpp`).
- 한계: UV를 삼각형 단위로 한 반복 구간으로 옮긴 뒤 U만 [0,1]로 자릅니다(U로 한 반복을 넘는 삼각형은 늘어남, V는 repeat). 노멀·이미시브 텍스처와 `MeshRenderer.material` 오버라이드는 굽지 않고, 금속성·거칠기는 텍스처별 삼각형 수 가중 평균 상수입니다. `doubleSided`는 셀 안에 하나라도 있으면 셀 전체에 켜집니다. 아주 비스듬한 서브픽셀 카드의 U 방향 비등방 탭은 여전히 이웃 칸에 닿을 수 있습니다(가로 여백 1타일).
