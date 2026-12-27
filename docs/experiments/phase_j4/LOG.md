# Phase J-4 — 얼굴 비율 프리셋, 인물 룩, 레이어드 단발

측정 환경: RTX 3070 Laptop 8 GB, Windows 11, 릴리스 빌드, 헤드리스, 2026-12-27. 새 기능은 모두 기본으로 꺼져 있습니다. 못 맞춘 것은 [IMPOSSIBLE.md](IMPOSSIBLE.md)에 있습니다.

## 결론

- **얼굴**: `.face.json` 프리셋 하나로 비율·눈·코·입을 바꿉니다. `ea_youth_natural`은 미간이 눈 하나 너비(0.98배)이고 상·중·하안부가 1 : 0.96 : 0.86입니다.
- **룩**: 암갈색 홍채와 소프트박스 반사, 가닥 눈썹, 입술 그라데이션, 볼·콧등 혈색을 더했습니다.
- **머리**: 가르마, 시스루 앞머리, 귀를 덮는 옆머리가 있는 단발입니다.
- **비용**: 얼굴이 화면을 채우고 단발을 켠 1080p 장면이 GPU 7.62 ms입니다. 같은 회차의 J-3b 얼굴 + 긴 머리는 8.54 ms입니다.

![비교 시트](shots/j4_sheet.jpg)

모든 칸은 같은 스튜디오 장면(`samples/skyline42/skyline42_j4_portrait.yun.scene.json`, Key·Fill·Rim)을 같은 렌즈로 찍은 엔진 렌더입니다. 실존 인물의 사진, 스캔, 랜드마크, 텍스처는 쓰지 않았습니다. 프리셋 값은 일반적인 해부학 비율에서 시작해 렌더 결과를 보며 손으로 정했습니다.

## 1. 얼굴 프리셋

처리 순서는 얼굴 분석 → 국소 세분화 → 조형 → 평활화 → 쌍꺼풀입니다.

- **호환**: 원본 정점 번호와 스킨 가중치를 유지하고, 새 정점은 기존 두 정점 사이에만 놓습니다. 그래서 ARKit 52 모프, 표정 주름, 속눈썹, 자세 보정이 같은 코드로 만들어집니다.
- **눈 감기**: 눈이 커지면서 감을 때 안구가 눈꺼풀을 뚫었습니다. 눈꺼풀이 안구 곡면을 따라 내려오게 했습니다(`lid_ball_m`, 프리셋이 있을 때만).
- **실패 처리**: 얼굴을 찾지 못하거나 프리셋이 잘못되면 원래 얼굴로 그립니다.

`character.status`의 `face`가 돌려주는 치수(mm)입니다.

| 항목 | 원본 | ea_youth_natural |
|---|---|---|
| 눈 너비 | 24.8 | 31.2 |
| 미간 | 43.4 | 30.5 |
| 미간 / 눈 너비 | 1.75 | 0.98 |
| 중안부 | 74.6 | 63.6 |
| 하안부 | 64.5 | 56.8 |
| 광대 높이 너비 | 152.8 | 146.2 |
| 입 높이 턱 너비 | 128.6 | 112.9 |
| 입 너비 | 54.0 | 42.4 |
| 정점 수 | 13,380 | 71,187 |

## 2. 룩과 머리

- **피부·눈**(`skin/j4_youth.skin.json`의 `portrait`): 별도 셰이더 permutation입니다. 켜지 않으면 기존 셰이더와 같습니다.
- **눈썹**(`brow_strands`): 한쪽 420가닥을 속눈썹 리본 패스에서 그립니다. 멀어지면 옅은 음영이 대신합니다.
- **단발**(`hair/j4_layered_bob.hair.json`): J-1 성장기에 층(`layer_m`), 안으로 말린 끝(`tuck`), 앞머리(`bangs_*`), 귀 덮기(`over_ears`)를 더했습니다.

## 3. 반복 보정에서 바꾼 것

| 회차 | 보인 문제 | 바꾼 것 |
|---|---|---|
| 1~2 | 지나치게 뜬 눈, 칼날 같은 콧대, 눈 감을 때 안구 관통 | 눈 높이 축소, Taubin 평활화, 안구 곡면을 따르는 눈꺼풀 |
| 3~4 | 밀랍 같은 피부, 그린 듯한 눈썹 | `portrait` 룩, 가닥 눈썹, 하늘색 환경광을 화이트밸런스로 보정 |
| 5~8 | 넓게 퍼진 코, 튀어나온 귀 | 콧등 둥글리기, 귀 눕히기, 단발과 앞머리 추가 |
| 9~11 | 긴 얼굴, 여전히 작은 눈 | 얼굴 길이 187 mm, 눈 30.5 mm, 조명 좌우 반전 |
| 12~14 | 혈색이 안 보임 | 표정이 없을 때 옛 셰이더로 그리던 버그 수정, 입술 그라데이션, 입 너비 0.9배 |
| 15 | 귀 위에서 머리카락이 분수처럼 솟음 | 옆머리 벽에서 빗질 방향이 위를 향하던 것을 아래로 제한 |
| 16 | 눈 안쪽의 멍 같은 그늘, 미간 V자, 입꼬리 자국 | 눈구석 음영 보정, 미간을 부드럽게 연결, 입 안 칠의 범위 제한 |
| 17 | 머리색이 검정에 가까움 | 멜라닌 0.90 → 0.85 |

## 4. 비용

J-3 장면, 1080p, GPU 잠금을 잡고 쟀습니다. 세 번 잰 것 중 가장 낮은 값이며 괄호는 프레임 p50입니다.

| 카메라 | J-3b + 긴 머리 | J-4 + 단발 | J-4 민머리 |
|---|---|---|---|
| 얼굴 | 8.54 (9.28) | **7.62** (8.36) | 3.14 (3.70) |
| 얼굴, 미소 | — | 7.80 (8.92) | — |
| 정면 상반신 | 6.58 (7.24) | 5.39 (6.07) | 3.07 (3.58) |

- 전체가 싸진 것은 단발이 긴 머리보다 가벼워서입니다. 피부 표면만 보면 0.448 → 0.513 ms로 늘었고, 속눈썹 패스는 눈썹까지 그려 0.016 → 0.024 ms입니다.
- `load_ms`: 민머리 0.16 → 1.09초, 머리 포함 1.22 → 3.15초(머리 모양이 다름). 조형은 0.34초입니다.
- 모프 생성의 대칭 오차 계산이 정점 수의 제곱이어서 세분된 얼굴에서 매우 느렸습니다. 결과가 같은 정렬 탐색으로 바꿔 디버그 테스트가 272초에서 17초로 줄었습니다.

## 5. 게이트

- **꺼짐 = 0 px**: 변경 전 플레이어와 다섯 장면을 비교했고 패스 목록과 VRAM도 같습니다. J-3·J-3b 피부, J-1·J-3b 머리, 표정을 켠 여섯 조합의 24장도 0 px입니다. 이 비교에서 옛 플레이어는 옛 셰이더 폴더에서 실행했습니다.
- **성능 게이트(경로 D 공용 에셋 복사본, 3회)**: 첫 실행에서 PASS. `pathd_d12_player` p50 12.87 / p99 13.97 ms, `pathd_d12_review_cam` 12.92 / 14.30 ms(한도 p50 15). coast 4.37, canyon 1.96, meadow 2.57 ms.
- **Vulkan 검증 오류 0**: 비교 시트의 네 조합(표정 포함)과 MHR 몸에서 검증 레이어가 켜진 것을 확인했습니다.
- **빌드**: 디버그·릴리스 `/W4 /WX`에서 우리 코드 경고 0. 컴포넌트 필드가 늘어 `prefab_loader.cpp`와 `editor_mcp_sync.cpp`에 `/bigobj`를 붙였습니다.
- **디버그 테스트**: 1,287개(6개로 나눠 병렬) 중 실패 0, 건너뜀 4(Steam Audio 3, VFX 플립북 1). 첫 실행에서는 6개가 실패했습니다. 5개는 새 작업공간의 `sdk/ts`에 esbuild가 없어서였고 `npm ci` 뒤 통과했습니다. `update_engine_selftest`는 다른 테스트와 병렬일 때 실패했고 다시 돌려 통과했습니다. 전체 실행 뒤에 바뀐 대칭 오차 계산은 관련 테스트 37개로만 다시 확인했습니다.
- **라이선스·SBOM**: `check_packs.py`, `check_third_party_licenses.py`, `skills_sync.py --check` 통과. 새 외부 구성 요소와 모델은 없습니다.

## 6. 공개 헤더 변경 (더하기만)

- 새 헤더 `facial/face_sculpt.hpp`, `ecs` `SkinnedCharacter::face`
- `facial/face_shapes.hpp`: `FaceBuildParams::{rest_normals, rest_indices, refined_parents, lid_ball_m}`
- `animation/skin_look.hpp`: `SkinPortraitRecipe`, `BrowStrandRecipe`, `LidCurve`, `lid_curve`, `make_brows`
- `animation/hair_groom.hpp`: `over_ears`, `layer_m`, `tuck`, `tuck_length_m`, `bangs_*`
- `animation/pose_correctives.hpp`: `append_vertex_blends`
- `render/skin_shading.hpp`: `SkinPortrait`, `SkinEye::curve`, `SkinFaceFrame::curve`

## 7. 다시 실행하기

```powershell
python -P docs/experiments/phase_j4/tools/j4.py sheet --validation --out <폴더>
python -P docs/experiments/phase_j4/tools/j4.py look --hair hair/j4_layered_bob.hair.json --poses rest,smile --out <폴더>
```

원본 캡처는 `%LOCALAPPDATA%\YunReal\phase_j4_shots`에 있습니다.
