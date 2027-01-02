# 실사·시네마틱 룩 프리셋 사전 (17종 + 내장 8종)

`petergpt/cpp-3d-styles` (MIT, 커밋 `21d98c16`)의 실사·시네마틱 촬영·대기·조명·톤 기법을 YunReal의 실제 `LookPresetPack`(`DirectionalLight`, `SkyAtmosphere`, `PostProcessVolume`) 파라미터로 재구성한 경량 룩 사전입니다.

> **검증 상태 표기**: 엔진 내장 8종(`내장`), 실제 MCP 렌더 검증 4종(`검증: 우수/양호/조건부 양호`), C++ 스키마 정적 검증만 마치고 GPU 렌더 캡처는 미수행한 13종(`미검증`)으로 구분합니다.
> **야간 프리셋 7종 제외 사유**: 초기 후보였던 야간 7종(`wet_street_night`, `sodium_vapor_night`, `moonlit_silhouette`, `neon_rain_night`, `sea_fog_night`, `tungsten_night_film`, `anamorphic_night_shallow`)은 실제 렌더 비교에서 실용광 없는 야외 씬 암부 99% 칠흑 및 실용광·날씨(`weather.set`) 별도 배치 필수 문제로 제외했습니다.

## 1. 빠른 조회 및 MCP 적용

```powershell
# 한국어·영어·패싯 검색 (내장 8종 + 팩 17종 통합)
python -P tools/look_presets/look_query.py find 계곡 황금빛
python -P tools/look_presets/look_query.py find --verified verified --source pack
python -P tools/look_presets/look_query.py show golden_valley_haze
python -P tools/look_presets/look_query.py related bleach_bypass
```

엔진 MCP 적용 시 중복 체계 없이 기존 `look.list_presets`와 `scene.apply_look_preset`의 `look_pack_path`를 그대로 사용합니다. `look_pack_path`는 **현재 로드된 씬 파일 폴더 기준 상대 경로**(예: 프로젝트 내 팩 경로, 엔진 씬이면 `../../../../tools/look_presets/cinematic_looks.pack.json`)로 넘깁니다.

```json
{
  "tool": "scene.apply_look_preset",
  "arguments": {
    "look_preset": "golden_valley_haze",
    "look_pack_path": "../../../../tools/look_presets/cinematic_looks.pack.json",
    "look_overrides": { "post_process_volume": { "exposure_ev": 0.25 } }
  }
}
```

## 2. 엔진 내장 룩 프리셋 (8종, `look_pack_path` 생략 가능)

| 이름 | 상태 | 핵심 용도 |
|---|---|---|
| `studio_pbr` | 내장 | 재질 검수용 중립 스튜디오(안개 0, 중립 톤) |
| `cinematic_agx` | 내장 | 펀치감 있는 필름 AgX 기본 톤·비네트·입자 |
| `daylight_exterior` | 내장 | 고각 태양·옅은 구름·맑은 야외 주간 |
| `cine_golden_hour` | 내장 | 저각 황금 태양·전방 산란 연무·따뜻한 그레이드 |
| `cine_storm` | 내장 | 짙은 먹구름·차가운 저채도 폭풍 |
| `jeju_morning_haze` | 내장 | 동쪽 저각 태양·바다 해무·부드러운 대비 |
| `jeju_overcast_wind` | 내장 | 빠르게 흐르는 층운·서늘한 흐린 날 |
| `jeju_golden_coast` | 내장 | 서해안 호박빛 노을·풍부한 따뜻한 톤 |

## 3. 실사·시네마틱 팩 17종 (`tools/look_presets/cinematic_looks.pack.json`)

### 자연광·시간대 (5종)

| 이름 | 상태 | 조명·안개·톤 핵심값 | 미지원 기능 / 주의 |
|---|---|---|---|
| `hard_sunlight_day` | 검증: 양호 | 고도 24°, 110k lux, 안개 0.002, `contact_shadows_enabled` true, 미세음영 0.45 | 미지원: 유색 투명 필터 투과 그림자. 실내/개방 하늘 씬에서 배경 하늘이 다소 밝을 수 있음 |
| `dappled_canopy_day` | 미검증 | 고도 32°, `foliage_transmission` 0.85, 안개 0.009, 접촉 그림자 활성 | 수관 지오메트리·식생 배치와 연계 |
| `golden_valley_haze` | 검증: 우수 | 고도 10°, `fog_anisotropy` 0.78, `fog_sky_ambient` 0.6, `fog_smooth_froxels` true | `fog_smooth_froxels`+구름으로 15 ms 예산 점검 필요 |
| `glacial_backlight` | 미검증 | 고도 12°, EV −0.35, `lens_flare_intensity` 0.1, 안개 전방 산란 0.76 | 눈/얼음 고알베도 클리핑 노출 확인 |
| `natural_documentary` | 미검증 | 고도 42°, 중립 WB, 대비 0.98, 채도 0.94, 필름 입자 0.2 | 과장 없는 사실적 다큐멘터리 기준 |

### 안개·대기·날씨 (3종)

| 이름 | 상태 | 조명·안개·톤 핵심값 | 미지원 기능 / 주의 |
|---|---|---|---|
| `aerial_haze_tele` | 미검증 | 고도 18°, `aerial_perspective_strength` 2.0, `mie_scattering` 8e-6, 최대거리 600m | 망원 렌즈(85–200mm) 구도와 조합 |
| `thunderhead_dusk` | 미검증 | 고도 7°, `cloud_type` 0.88, `cloud_density` 1.6, 채도 0.7, EV −0.65 | 미지원: 구름 내부 번개 발광 애니메이션(스크립트 별도) |
| `towering_cumulus_day` | 미검증 | 고도 48°, `cloud_type` 0.92, `cloud_thickness_m` 3400, 구름 그림자 1.0 | 광활한 야외 지형·해안선 씬에 적합 |

### 필름·색보정·카메라 톤 (2종)

| 이름 | 상태 | 조명·안개·톤 핵심값 | 미지원 기능 / 주의 |
|---|---|---|---|
| `bleach_bypass` | 검증: 우수 | 대비 1.28, 채도 0.42, 미세음영 0.5, 입자 0.35 | 미지원: 채널별 비선형 은잔류 커브 LUT |
| `monochrome_pushed_35mm` | 검증: 조건부 양호 | 채도 0.0, 대비 1.32, 입자 0.48, 비네트 0.38 | 미지원: RGB 흑백 컬러 필터 믹서. 깊은 숲 그늘 씬에서는 `exposure_ev` 상향 보정 필요(암부 클리핑 주의) |

### 스튜디오·실내·명암 (4종)

| 이름 | 상태 | 조명·안개·톤 핵심값 | 미지원 기능 / 주의 |
|---|---|---|---|
| `noir_chiaroscuro` | 미검증 | 고도 15°, IBL 0.22, 대비 1.38, 채도 0.0, 비네트 0.45 | 미지원: 고보(gobo) 투영 텍스처(실제 차폐물로 연출) |
| `single_practical_warm` | 미검증 | IBL 0.25, EV −0.8, 따뜻한 WB `[1.08,0.98,0.86]`, GTAO 1.25 | 실내 핵심 `PointLight` 1~2개와 조합 |
| `dark_rim_studio` | 미검증 | `sky_intensity` 0.12, IBL 0.2, 대비 1.22, EV −0.85 | 미지원: 직사각형 스트립 에어리어 라이트 |
| `nordic_window_day` | 미검증 | 흐림 0.72, EV +0.25, 대비 0.95, `gtao_radius` 0.9, 접촉 그림자 | 실내 건축·가구 자연광 검수용 |

### 특수 실사·수중·접사 (3종)

| 이름 | 상태 | 조명·안개·톤 핵심값 | 미지원 기능 / 주의 |
|---|---|---|---|
| `underwater_teal` | 미검증 | 고도 68°, 안개 밀도 0.095, 가시거리 45m, 전방 산란 0.85, 청록 WB | 미지원: 수면 반분할(over-under) 평면 포트 굴절 경계선 |
| `macro_shallow_studio` | 미검증 | `dof_enabled` true, 초점 1.2m·f/2.0, `gtao_radius` 0.4, 접촉 그림자 0.2m | 근접 소품·재질 디테일 샷용 |
| `high_key_overcast` | 미검증 | 흐림 0.9, `sky_intensity` 1.35, EV +0.65, 채도 0.0, 대비 0.92 | 미니멀 실루엣·고노출 흑백 연출 |
