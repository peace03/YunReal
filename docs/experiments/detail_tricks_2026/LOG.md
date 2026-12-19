# 항목 176: 저비용 실사 마감·건축 착시 4종 묶음

목표: 패스를 거의 늘리지 않는 값싼 기법 4종으로 AI 장면의 "CG 느낌"을 줄인다. 대상은 표면 불완전함, MS1에서 지적된 지형 암벽, 오두막 창 안쪽, 렌즈 마감이다.
가드레일: 합계 ≤ 0.4 ms, 1080p p50 ≤ 15.0 ms, 검증 오류 0, 실사도 회귀 금지. 효과 미달 항목은 킬하고 기록한다([`IMPOSSIBLE.md`](IMPOSSIBLE.md)).

## 결론

| 항목 | 결과 | 비용(1080p, 패스 차이) | 자체 실사도 |
|---|---|---|---|
| 1 표면 마감(매크로 변화·미세 노멀·지문·스크래치·먼지) | 구현했으나 **자동 적용은 킬**, 옵션으로 남김 | G-버퍼 +0.15 ms | +0.02(스캔 에셋에서 거의 안 보임) |
| 2a 지형 암벽 디테일(층리 + 엇갈린 절리) | **채택**, 룩 프리셋 자동 적용 | 지형 G-버퍼 +0.03~0.06 ms(잡음 ±0.05) | 해안 곶 +0.1 |
| 2b 절차 데칼(균열·물 얼룩·이끼·때) + 트림 시트 `uv_rect` + MCP `scene.add_decals` | **채택**(장면별로 AI가 배치) | 데칼 18개 +0.04 ms | 바위 이끼·벽 때 +0.03~0.05 |
| 3 다중 인테리어 매핑(방·가구·커튼·램프) | **채택**(창 재질 옵션) | G-버퍼에 포함(창 픽셀만) | 창 +0.05 |
| 4a 렌즈 마감(필름 그레인 0.2 + 색수차 0.002 + 기존 비네팅) | **채택**, 룩 프리셋 자동 적용 | 톤맵 +0.03 ms | +0.02~0.03 |
| 4b 갓레이 카드 `LightShaft` | 기능은 남기고 **경로 D에서 킬** | 기둥 4개 +0.32 ms | 경로 D의 낮은 해에서는 주황 얼룩 |

- 채택한 세트(암벽 디테일·그레인·색수차·인테리어·데칼)를 경로 D에 켜면 패스 합은 **+0.21 ms**였다(표면 마감 포함, 갓레이 제외). 해안의 룩 세트는 +0.26 ms(표면 마감 포함), 계곡은 +0.03 ms였다. 모두 0.4 ms 안이다. 자동 적용분(암벽·그레인·색수차)만 보면 +0.06~0.1 ms다.
- 모두 기본 꺼짐이다. 끈 상태에서 기준 실행 파일(5dd86e1)과 픽셀이 같았다. 경로 D 플레이어 시점과 계곡 2시점은 최대 차이 0이었다. 창 시점은 1 LSB 차이가 극소수 픽셀에 있었는데, 새 실행 파일을 두 번 돌린 차이와 같았다(실행 잡음).
- 검증 레이어를 켜고 경로 D(갓레이 포함 전부)·계곡·해안을 60프레임 돌렸다. stderr가 비어 검증 오류는 0이다. 새 GPU 테스트도 `validation_error_count() == 0`을 확인한다.
- 실사도 합: 경로 D +0.05~0.08(인테리어 + 데칼 + 그레인), MS1 해안 곶 +0.1(암벽)이다. 회귀는 없었다. 끈 상태는 비트 동일하고, 켠 세트는 시각 비교로 회귀가 없음을 확인했다.

## 1. 구현

| 기능 | 위치 | 데이터 |
|---|---|---|
| 표면 마감 | `shaders/pbr/surface_detail.slang` `apply_surface_detail`, G-버퍼 | `PostProcessVolume.surface_detail`, 재질 `surface_detail`(몫, 0 = 제외) |
| 암벽 디테일 | 같은 파일 `apply_rock_detail`, 지형 G-버퍼 | `PostProcessVolume.rock_detail`, `rock_detail_scale` |
| 절차 데칼 | `shaders/pbr/decal.slang` `proc_decal`, `engine/scene/src/scene_decals.cpp` | `Decal.kind`, `pattern_scale_m`, `seed`, `uv_rect`, MCP `scene.add_decals` |
| 인테리어 매핑 | `shaders/pbr/interior_mapping.slang`, G-버퍼 | 재질 `interior_depth`, `interior_room_size`, `interior_room_offset`, `interior_seed`, `interior_light`, `interior_light_color`, `interior_curtains`, `interior_brightness` |
| 필름 그레인 | `shaders/postfx/tonemap_agx.slang` | `PostProcessVolume.film_grain` |
| 갓레이 카드 | `shaders/pbr/light_shaft.slang`, `engine/render/pbr/src/light_shaft_pass.cpp`, RDG `light_shafts` | 컴포넌트 `LightShaft` |
| 공용 잡음 | `shaders/common/proc_noise.slang` | 해시, 값 잡음(해석적 기울기), fBm, Voronoi 경계 |

필드별 설명은 `docs/architecture/03-ecs-and-scene-schema.md`, 패스는 `02-rhi-and-render-graph.md`, MCP 도구는 `05-ai-bridge-and-mcp.md`에 있다. AI 자동 적용은 룩 프리셋으로 한다. `engine/scene/src/look_builtin.hpp`의 사실적 프리셋 7종과 `prompt_to_scene/stage3/biome_looks.json`이 `rock_detail 1`, `film_grain 0.2`, `chromatic_aberration 0.002`를 켠다.

## 2. 진행 기록

### 인테리어 매핑 (항목 3)

- 첫 스모크에서 창이 하얗게 날아갔다. 램프 복사 6은 이 엔진 단위(해 30000 lux = 1, 노출 2^2.5)에서 너무 밝았다. 낮 기본값은 0.05다.
- 방이 창보다 훨씬 커서(3 × 2.4 m 방에 창 일부) 바닥·뒷벽 그라데이션만 보였다. 그래서 "UV 한 칸 = 창 하나, 방 = 칸 × 2.6"으로 바꿨다.
- 방 좌표를 디버그 출력하니 세로가 거울처럼 뒤집혀 있었다. 박스 UV의 v는 아래로 커지는데 종법선은 위를 향했기 때문이다. 화면 미분 부호로 축 방향을 맞추고 축 벡터는 메시 탄젠트를 쓴다(`shots/interior_parallax_debug.jpg`: 방 좌표가 뒷벽·옆벽·천장·가구로 갈린다).
- 표면 마감의 미세 노멀 때문에 방 이음선이 물결쳐서, 방 추적에는 기하 법선을 쓴다.
- 밝은 베이지 벽은 "벽 그림"처럼 보였다. 그래서 통나무 벽(어두운 갈색 + 이음선), 러그, 액자·선반, 탁자, 커튼(밝기 배율과 무관하게 창빛을 받음)으로 바꿨다. 최종 설정은 `steps/final_pathd.json`의 `window_interior_d176`(깊이 3, 칸 1.1 × 0.9, 밝기 0.6, 램프 0.05)이다.
- 결과: `shots/interior_window_off_on.jpg`. 끈 상태는 어두운 유리에 하늘 반사만 있다. 켠 상태는 통나무 벽 모서리·바닥 판재·가구가 시차를 갖고 보이고, 유리 반사는 그대로다. 플레이어 시점(`shots/pathd_player_off_on.jpg`)에서는 두 창이 사람 사는 방처럼 따뜻하게 읽힌다.

### 데칼 (항목 2b)

- 첫 결과는 벽에 흰 얼룩이 생겼다. 원인은 데칼 블렌드(`lerp`)와 "흰색 → 어둡게" 패턴의 불일치였다. 어둡게 하는 종류를 거의 검은 색 + 알파로 바꿨다(= `바탕 × (1 − a)`).
- 이끼는 위를 향한 면에 모이게 했고(`surf_n.y`), 색은 실제 이끼 알베도(약 0.1)로 낮췄다(`shots/decal_rock_moss_off_on.jpg`).
- `scene.add_decals`의 세 모드는 지형 경사 산포, 바위 감싸기(4면 + 윗면), 법선 지정 단일 배치다. MS1 계곡·해안에서 경사 38° 이상 산포(균열 60개, 물 얼룩 40개)도 확인했다. 원경 암벽에서는 데칼보다 암벽 디테일이 훨씬 잘 보인다.

### 지형 암벽 (항목 2a, MS1 지적)

- MS1 해안 곶·계곡 사면을 `stage3/*/steps/s1`·`s2`·`s2b`로 다시 만들어 비교했다(`steps/ms1_rock.json`).
- Voronoi 균열망은 도자기 빙렬처럼 보여 킬했다. 층마다 엇갈린 수직 절리와 블록 톤으로 바꾸니 해안 곶이 층리·절리가 있는 퇴적암 절벽으로 읽히고, 절벽 UV 늘어짐도 덜 보였다(`shots/rock_detail_coast.jpg` 위에서부터 끔·Voronoi·절리). 계곡 근경 사면에도 층리와 절리가 생겼다(`shots/rock_detail_canyon.jpg`). 계곡 능선의 톱니 실루엣(MS1 결함 7)은 셰이딩 문제가 아니어서 그대로다.

### 렌즈 마감·갓레이 (항목 4)

- 필름 그레인은 톤맵·LUT 뒤 중간톤 위주로 넣는다. 0.2면 1080p에서 겨우 보이는 정도다. 색수차는 기존 파라미터를 0.002(모서리 약 2 px)로 쓴다.
- 갓레이: 처음 구현은 단위를 잘못 잡아 3만 배 밝았고(럭스 그대로), 렌더 패스 이름이 RDG 이름과 달랐다. 둘 다 고쳤다. 경로 D의 해는 고도 8°라 기둥이 수평으로 누워 주황 얼룩이 되었다. 가는 기둥 4개는 거의 안 보이면서 +0.32 ms였다(`shots/light_shaft_pathd_killed.jpg`). 경로 D에서 킬했다.

## 3. 측정

`steps/bench.json`: `mcp_bench.py`, 1080p 300프레임 p50, 단일 프레임 패스 측정 7회 중앙값, 3회(변형을 번갈아), 기준 실행 파일은 5dd86e1 릴리스 빌드(별도 작업 트리)다. 결과는 [`results/bench.bench.json`](results/bench.bench.json)이다.

| 변형 | 회차별 p50 (ms) | 중앙값 | GPU 합 중앙값 |
|---|---|---|---|
| base_d12(기준 실행 파일) | 16.42 / 15.45 / 15.14 | 15.45 | 12.33 |
| new_d12_off | 15.58 / 14.98 / 14.73 | 14.98 | 12.36 |
| new_d12_finish(표면·암벽·그레인·색수차) | 15.92 / 15.86 / 15.13 | 15.86 | 12.36 |
| new_d12_all(+ 인테리어·데칼 18개·갓레이 4개) | 15.72 / 15.30 / 15.92 | 15.72 | 12.82 |
| new_canyon_off / finish | 11.28 / 14.76 / 13.78 · 15.32 / 14.68 / 13.95 | 13.78 · 14.68 | 11.29 · 10.28 |
| new_coast_off / finish | 11.22 / 10.74 / 10.81 · 12.08 / 11.77 / 11.05 | 10.81 · 11.77 | 8.43 · 8.82 |

- 이 회차는 기계가 느렸다. 같은 기준 실행 파일이 항목 174 기록(12.06 ms)보다 3.4 ms 느린 15.45 ms였고, 회차 사이 p50 흔들림도 ±1 ms였다. 그래서 p50 ≤ 15.0 ms 가드레일은 이 회차의 절대값으로 판정할 수 없다. 기능 비용은 패스 시간 차이로 잰다. 경로 D 채택 세트 +0.21 ms를 항목 174 기준 12.06 ms에 더하면 약 12.3 ms로, 가드레일 안이다.
- 패스 차이(중앙값, ms):

| 패스 | 경로 D finish | 경로 D all | 해안 finish | 계곡 finish |
|---|---|---|---|---|
| `pbr_gbuffer`(표면 마감 + 인테리어) | +0.160 | +0.151 | +0.151 | +0.019 |
| `terrain_gbuffer`(암벽 디테일) | +0.026 | −0.006 | +0.055 | −0.007 |
| `PostFx_TonemapAgX`(그레인) | +0.034 | +0.030 | +0.054 | +0.029 |
| `pbr_decals`(데칼 18개) | | +0.039 | | |
| `light_shafts`(기둥 4개) | | +0.318 | | |
| 합 | +0.221 | +0.531 | +0.263 | +0.034 |

- 끈 상태 비용: 기준 대비 `pbr_gbuffer` +0.014, `terrain_gbuffer` +0.069 ms였다. 지형은 같은 실행 파일 안의 변형끼리도 ±0.05 ms 흔들려(경로 D all 0.761 < off 0.767) 잡음 범위다.
- 검증: `steps/validation.json`(검증 레이어 켬, 60프레임) 3변형, `out/val` stderr 0바이트. 결과 [`results/validation.bench.json`](results/validation.bench.json).
- 비트 동일: `steps/ab_off.json`을 기준·새 실행 파일로 찍고 새 실행 파일로 한 번 더 찍었다. 경로 D 플레이어, 계곡 플레이어·리뷰 시점은 최대 차이 0, 창 시점은 최대 1 LSB였다(새 실행 파일끼리도 같음).

## 4. 테스트

- `tests/unit/runtime/test_runtime_detail_tricks.cpp`(`[detail_tricks][gpu]`, 검증 레이어 켬): 0 값은 그대로이고, 표면 마감은 광택 상자를 바꾸되 `surface_detail 0` 바닥은 그대로다. 그레인은 프레임마다 바뀌고 평균이 0이다. 인테리어는 창 상자만 바꾼다. 때 데칼은 상자 안만 어둡게 한다. 갓레이는 빛을 더하고 `light_shafts` 패스가 생겼다가 엔티티를 지우면 사라진다. 실행 잡음(GTAO 등)이 있어 "그대로"는 잡음 바닥의 2배 + 0.05 이내로 판정한다. 비트 동일은 위 A/B 캡처가 맡는다.
- `tests/unit/scene_script/test_scene_decals.cpp`: 경사 필터 산포(결정론, 램프 법선), 벽 물 얼룩의 위쪽 축, 감싸기 5개, 잘못된 입력 거부.
- 전체: `scripts/build.ps1 -Preset windows-msvc-debug -Test` → 805개 중 803개 통과, `/W4 /WX` 경고 0(서드파티 simdutf 경고는 기존 그대로). 실패 2개 중 "Terrain G-Buffer pass fits the 1080p budget"은 기존부터 실패하던 GPU 시간 한도다(`lighting_2026/LOG.md`·`audio_2026/LOG.md` 기록). "ECR-G09 streaming 11: a cell-load frame adds < 3 ms"는 시간 한도 테스트로, 다시 돌리니 디버그 2회·릴리스 1회 모두 통과했다. 마지막 셰이더·룩 프리셋 수정 뒤 증분 빌드로 룩 프리셋·데칼·`[detail_tricks]` 테스트를 다시 돌려 통과했다.

## 포트폴리오 반영

| 컷 | 파일 | 한 줄 |
|---|---|---|
| 오두막 창 인테리어 | [`shots/interior_window_off_on.jpg`](shots/interior_window_off_on.jpg) | 방 지오메트리 없이 통나무 벽·바닥·가구가 시차를 갖고 보이는 창, 유리 반사는 그대로 |
| 경로 D 전체 | [`shots/pathd_player_off_on.jpg`](shots/pathd_player_off_on.jpg) | 인테리어·데칼·암벽·그레인·색수차(+ 표면 마감) 켬/끔, 패스 합 +0.21 ms |
| 해안 곶 암벽 | [`shots/rock_detail_coast.jpg`](shots/rock_detail_coast.jpg) | 하이트맵 절벽에 층리 + 엇갈린 절리, Voronoi 균열망(가운데)은 킬 |
| 계곡 사면 | [`shots/rock_detail_canyon.jpg`](shots/rock_detail_canyon.jpg) | 근경 사면의 층리·절리, 지형 G-버퍼 비용 잡음 수준 |
| 바위 이끼 데칼 | [`shots/decal_rock_moss_off_on.jpg`](shots/decal_rock_moss_off_on.jpg) | `scene.add_decals` 감싸기 한 번, 윗면에 모이는 이끼 + 균열 |
| 인테리어 방 좌표 | [`shots/interior_parallax_debug.jpg`](shots/interior_parallax_debug.jpg) | 방 좌표 디버그 출력(뒷벽·옆벽·천장·가구가 갈림) |
| 킬 기록 | [`shots/light_shaft_pathd_killed.jpg`](shots/light_shaft_pathd_killed.jpg), [`shots/surface_detail_weak.jpg`](shots/surface_detail_weak.jpg) | 낮은 해의 갓레이, 스캔 에셋 위 표면 마감 |

## 5. 재현

```powershell
. .\scripts\vulkan_env.ps1
python -P docs/experiments/detail_tricks_2026/tools/make_steps.py           # steps/*.json
python -P docs/experiments/detail_tricks_2026/tools/dt_mcp.py docs/experiments/detail_tricks_2026/steps/final_pathd.json --var WHO=final --validation
python -P docs/experiments/cheap_fake_rendering/tools/mcp_bench.py docs/experiments/detail_tricks_2026/steps/bench.json --runs 3 --out docs/experiments/detail_tricks_2026/out/bench
python -P docs/experiments/detail_tricks_2026/tools/pair.py <out.jpg> <a.png> <b.png> --crop x0,y0,x1,y1 --labels off,on
```

경로 D 에셋은 `prompt_to_scene/scene_d`의 준비 단계로, MS1 장면은 `stage3/<장면>/steps/s1_terrain.json`, `s2_import.json`, `s2b_import.json`으로 만든다. 기준 실행 파일은 `../jellyfish-base`(5dd86e1 릴리스 빌드)에 둔다(`steps/bench.json`, `steps/ab_off.json`의 `--exe`/`--cwd`).

## 6. 남은 문제

1. 갓레이 카드는 낮은 해에서 쓸모가 없고, 화면을 크게 덮으면 비싸다(기둥 4개 0.32 ms). 실내 창빛이나 한낮 숲 틈 장면에서 다시 평가해야 하고, 반해상도 적분을 후보로 둔다.
2. 표면 마감은 스캔 에셋에서 효과가 작다. 텍스처 없는 생성 메시가 많은 장면에서 다시 평가한다.
3. 인테리어는 창마다 방이 다르지만 칸 크기가 하나라서, 크기가 다른 창(경로 D 0.9 m / 1.1 m 창)은 커튼 위치가 조금 어긋난다. 창별 칸 크기는 재질을 나누면 된다.
4. 이번 측정 회차의 절대 p50은 기계 상태 탓에 이전 기록보다 3 ms 이상 높았다. 조용한 기계에서 p50을 다시 재야 한다.
5. 계곡 능선의 톱니 실루엣과 침식 가장자리 함몰(MS1 남은 문제)은 셰이딩이 아니라 지형 형상 문제라 이 항목에서 다루지 않았다.
