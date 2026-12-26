# Phase J-2 — 파라메트릭 신체와 리그 (MHR)

측정 환경: RTX 3070 Laptop 8 GB, Windows 11, 릴리스 빌드, 헤드리스, 2026-12-26.

## 결론

Meta의 Momentum Human Rig(MHR)로 키·체격·비율이 다른 몸을 만들고, 엔진 표준 뼈대의 캐릭터로 바꾸고, 다른 캐릭터의 클립을 입힙니다. 네 체형이 요청 치수에 0.03 cm 이내로 맞고, 안드로이드의 클립을 발목 오차 4.2 mm 이내로 따라갑니다. 큰 굽힘에서는 관절 모양이 원본 MHR보다 못합니다. 자세한 한계는 `IMPOSSIBLE.md`에 있습니다.

![체형 4종과 자세 비교](shots/j2_pose_sheet.jpg)

맨 왼쪽이 클립 원본인 기존 안드로이드이고, 나머지 넷은 같은 클립을 리타깃한 MHR 몸입니다.

## 1. 라이선스 확인

| 항목 | 결과 |
|---|---|
| 코드 | `facebookresearch/MHR` v1.2.2(커밋 `137525d1`), 표준 Apache-2.0 본문 |
| 모델 데이터 | 릴리스 zip마다 든 `LICENSE.txt`가 저장소 `LICENSE`와 SHA-256까지 같음 → **Apache-2.0** |
| 게이트 | 없음. 로그인·약관 동의·토큰 없이 받음 |
| NOTICE | 업스트림에 **NOTICE 파일이 없음**. 저작권 고지 `Copyright (c) Meta Platforms, Inc. and affiliates.`와 전문을 실음 |

- 기록: `THIRD_PARTY_LICENSES.md`, AI SBOM(`packs/packs.json`의 `body` 팩과 `source_components`). 데이터는 로컬 모델 캐시에만 있습니다.
- 쓰지 않은 것: SMPL 변환 도구, PyMomentum, Unreal EULA 캐릭터·리그·DNA. 법률 검토는 아닙니다.

## 2. 만드는 과정

1. **몸** (`packs/body/tools/mhr_body.py`, NumPy): 뼈 길이 8개와 체형 성분 20개를 감쇠 가우스-뉴턴으로 풀어 치수 8개에 맞춥니다. 결과를 다시 재서 `yun.body_measurements` JSON으로 씁니다.
2. **뼈대**: MHR 관절 127개를 엔진 표준 56개로 합칩니다. `character.condition`이 비틀림 관절 6개를 더합니다.
3. **리타깃** (`yr::animation::retarget_humanoid_clip`): 기준 자세에서 벗어난 회전을 옮기고, 이동을 다리 길이 비율로 줄이거나 늘린 뒤, 발목을 IK로 고정합니다. 오차는 ozz가 재생한 자세로 잽니다.

| 체형 | 키 | 가슴 | 허리 | 엉덩이 | 다리 안쪽 | 최대 오차 |
|---|---|---|---|---|---|---|
| `tall_slim` | 1.90 m | 1.030 | 0.824 | 1.079 | 0.903 | 0.01 cm |
| `athletic` | 1.82 m | 1.080 | 0.850 | 1.030 | 0.848 | 0.03 cm |
| `curvy` | 1.66 m | 0.980 | 0.740 | 1.080 | 0.773 | 0.00 cm |
| `short_heavy` | 1.58 m | 1.086 | 1.032 | 1.118 | 0.736 | 0.00 cm |

| 리타깃(클립 5개 중 최악) | 다리 비율 | 발목 오차 | 팔 방향 오차 | 발 미끄러짐 |
|---|---|---|---|---|
| `tall_slim` | 1.096 | 4.2 mm | 0.03° | 0 |
| `athletic` | 1.025 | 3.2 mm | 0.02° | 0 |
| `curvy` | 0.941 | 2.3 mm | 0.03° | 0 |
| `short_heavy` | 0.898 | 1.5 mm | 0.03° | 10.5 mm |

## 3. 공개 헤더 변경

- 새 헤더 `yunreal/animation/clip_retarget.hpp`.
- `character_conditioner.hpp`: `BodyMeasurements`, `CharacterRetargetSource`, `CharacterSource::{modifications, body_measurements}`, `CharacterConditionOptions::retarget`, `CharacterConditionReport::{retargeted, body_measurements}`를 더했습니다.
- 더하기만은 아닌 변경 하나: `CharacterConditionOptions::target_height_m`이 `f32`에서 `std::optional<f32>`가 되었습니다. 생략하면 전처럼 1.78 m이고, 치수가 있는 소스만 제 키를 유지합니다.

## 4. 비용 (1080p, 빈 배경, 걷기 자세 고정)

| 장면 | 프레임 p50 | GPU | CPU | 스키닝 GPU | VRAM | 정점 |
|---|---|---|---|---|---|---|
| 캐릭터 없음 | 2.48 ms | 2.10 | 2.77 | 0 | 410 MB | 0 |
| MHR 1명 | 2.57 ms | 2.18 | 3.02 | 0.012 | 414 MB | 18,439 |
| 안드로이드 4명 | 2.75 ms | 2.36 | 3.59 | 0.037 | 418 MB | 53,520 |
| MHR 4명 | 2.80 ms | 2.37 | 3.53 | 0.044 | 426 MB | 73,756 |

- MHR 한 명은 GPU +0.08 ms, CPU +0.25 ms, VRAM +4 MB입니다. 네 명은 GPU +0.27 ms, CPU +0.76 ms, VRAM +16 MB입니다. 각 1회 측정이라 0.1 ms 안팎의 차이는 잡음일 수 있습니다.
- 처음 부를 때 GLB 읽기로 한 명 41 ms, 네 명 230 ms가 듭니다.
- 몸 만들기와 리타깃은 오프라인이라 게임 실행 비용이 없습니다.

## 5. 검증

- **꺼짐 = 0 px**: 수정 전(커밋 `b7df7f4`) 플레이어와 다섯 장면(1280×720)을 비교했습니다. 다른 픽셀 0, 패스 목록·프레임당 힙 할당·VRAM이 같습니다. 비교 자체의 잡음도 0 px입니다. 새 기능을 쓰는 샘플 장면은 없습니다.
- **성능 게이트(경로 D 공식 에셋, 3회 중앙값)**: 통과. 대체 구체 0건, 측정 중 다른 빌드 없음, GPU 락 사용.

| 케이스 | p50 (한도 15) | p99 | p99/p50 |
|---|---|---|---|
| `pathd_d12_player` | 13.03 ms | 15.87 ms | 1.22 |
| `pathd_d12_review_cam` | 12.92 ms | 13.99 ms | 1.08 |

- `pathd_d12_player` 1회차는 p99가 24.16 ms로 튀었습니다. 판정은 중앙값입니다. MS1 장면 3개는 공용 에셋에 없어 재지 못했습니다.
- **Vulkan 검증 오류 0**: 비교 시트의 여섯 자세 모두(검증 레이어 켜짐 확인).
- **빌드**: 디버그 `/W4 /WX`에서 우리 코드 경고 0(외부 QuickJS 경고만 있음).
- **SBOM·라이선스**: `check_packs.py` 0건, `check_third_party_licenses.py` 통과.
- **디버그 테스트 1,229개**(4개씩 병렬): 통과 1,225, 건너뜀 4(Steam Audio 옵션 3, VFX 플립북 1). 첫 실행에서 `third_party_licenses_selftest` 1건이 실패했습니다. 새 고지를 시험용 목록에 넣지 않은 탓이라 고쳤고, 다시 돌려 통과했습니다. 지형 G-Buffer 시간 테스트도 통과했습니다.
- **팩 시험**: `test_mhr_body.py` 통과(모델 데이터 포함).

## 6. 해 보기

```powershell
python scripts/yunreal.py setup --packs body
$exe = "build/windows-msvc-release/apps/yunreal_player/yunreal_player.exe"
. .\scripts\vulkan_env.ps1
python -P docs/experiments/phase_j2/tools/j2.py make  --exe $exe
python -P docs/experiments/phase_j2/tools/j2.py sheet --exe $exe --out out --validation
python -P docs/experiments/phase_j2/tools/j2.py perf  --exe $exe
```

전체 캡처: `%LOCALAPPDATA%\YunReal\phase_j2_shots\` (오너가 삭제를 승인할 때까지 보관).
