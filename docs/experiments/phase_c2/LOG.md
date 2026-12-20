# Phase C 묶음 2 (항목 195): 해저 기지 에셋·기계/케이블·다이제틱 단말기·실사 마감·시선 설계

- 기준 엔진: `origin/main` `eadd0f9`(묶음 1 병합본). 측정 장비: RTX 3070 Laptop GPU(8 GB), Windows 11, Vulkan SDK 1.4.
- 계획: [`PLAN.md`](PLAN.md). 실패·포기·미룬 경로: [`IMPOSSIBLE.md`](IMPOSSIBLE.md). 도구: [`tools/`](tools/), 수치: [`results/`](results/), 캡처: [`shots/`](shots/)(960×540 JPEG 사본). 원본 1080p 캡처는 작업 트리 밖 `C:\Users\yph20\AppData\Local\YunReal\phase_c2_shots\raw\`.
- 비교 기준 실행 파일: 같은 기기에서 빌드한 `eadd0f9` 릴리스 플레이어(`git archive` 사본).
- 원본 게임의 이름·에셋·레벨·문구는 쓰지 않았다. 해저 기지의 공간 문법(압력 격벽 → 밸브 → 단말기 방)과 메커니즘만 자체 절차 생성 에셋(`self-generated`)으로 재현했다.
- 수치 표기: 시험 수치는 릴리스 빌드 `C2METRIC` 줄([`results/c2_test_metrics.txt`](results/c2_test_metrics.txt)), 프레임 시간은 `scripts/perf_gate.py` 3회 중앙값.

## 상태 요약

| 요청 | 상태 | 한 줄 결론 |
| :--- | :---: | :--- |
| 1. Asset Conditioner + 해저 기지 에셋 세트 | **완료** | `yr::asset::condition_asset` + MCP `asset.condition`: 단위·피벗·LOD 3단·콜라이더 프록시(기본 도형 / V-HACD hull 컴파운드 / 정적 메시)·PBR 범위 검사·라이선스 허용 목록·출처 사이드카. 레시피 13종(manifold CSG, lint 13/13 통과) + 절차 텍스처. 동적 바디 삼각형 메시는 거부 |
| 2. 기계 강체 + 압력 문 연출(C1-c) | **완료** | Jolt 힌지·슬라이더 **모터**, `HydraulicPiston`(LookAt + 로드 신장), `PressureDoor` 상태 기계(잠김 → 압력 평형(증기·호박색 깜빡임) → 볼트 해제 → 모터 개방 → 열림). 문 물리 non-finite 0, 열린 뒤 최대 속도 1.8e-6 m/s |
| 3. XPBD 케이블 + 단자 + 손 IK/HUD | **완료** | 서브스텝 6, 앵커 클램핑, 스텝당 broad phase 1회, 지지 탐침 + Coulomb 마찰, 잠재우기. SoftBody와 비교해 XPBD 채택(정지 RMS 0.006 vs 0.091 m/s). 두 뼈 IK 1인칭 팔, HUD 상태 레티클 |
| 4. 다이제틱 RTT 단말기 + MSDF + ECS 델타 세이브 | **완료** | `DiegeticScreen` 컴퓨트 RTT(`rtt://<이름>`), 런타임 MSDF 아틀라스(모서리 불일치 0.00133 vs SDF 0.00860), 실시간 `{Entity.value}` 템플릿. 델타 세이브 361,380 B → **617 B** |
| 5. 저비용 실사 마감(젖음·녹·결로) | **완료(새 셰이더 없음)** | 절차 텍스처(리브 패널 노멀·녹 줄무늬·그레이팅) + 기존 `Decal`(녹물·얼룩) + 재질 스칼라. 새 렌더 패스 0 |
| 6. 시선 설계 5원칙 + 디버그 뷰 | **완료(밸브 휘도 1건 미달)** | `PostProcessVolume.debug_view` 1 Value Check / 2 채도 / 3 5존(톤맵 끝, 0이면 셰이더 분기 없음과 동일 결과). 우프실론 v2 목표 문 화면 대비 **L\* +34.8**(v1 +6.8), 상태등 채도 0.52 vs 주변 0.20, 밸브는 L\* −10.5(색 단서로 대체, IMPOSSIBLE) |

가드레일:
- **1080p p50 ≤ 15.0 ms(경로 D D12)**: 아래 7절 표. 새 플레이어 p50 13.42~14.00 ms(기준 13.37~13.79 ms), 기준 `eadd0f9`와의 차이는 측정 잡음 범위.
- **perf_gate P99**: 경로 D 2건(player / review_cam) 새·기준 모두 통과. 우프실론 v2 자체 예산(p50 15 ms, p99 25 ms, 힙 할당 p99 9,000) 통과(7절).
- **기능 꺼짐 = 비트 동일**: 기준 vs 새 플레이어 1080p `render.capture_aov` lit 48프레임, 경로 D D12 player·review_cam, 묶음 1 우프실론 그레이박스 ViewEntry·ViewDoorApproach **4장 모두 0픽셀 차이**, 새 플레이어 재실행끼리도 0픽셀. [`results/bit_identity.json`](results/bit_identity.json), 도구 [`tools/bit_identity.py`](tools/bit_identity.py)
- **검증 오류 0**: perf_gate(검증 레이어 켬) 경로 D·우프실론 v1/v2 모두 `validation_errors 0`, 캡처 세션(검증 켬)도 0.
- **물리 폭발 0**: 문 시퀀스·1인칭 밸브 세션 non-finite 0, 케이블 4개 모두 잠듦, 기계 시험 폭발 0.
- **기존 테스트**: 전체 디버그 861/861 통과(환경 문제 53건은 `npm ci` 뒤 재실행 통과, 8절).

## 1. 물리 보강(오너 기준 ①~④)

### 1.1 콜라이더 게이트와 V-HACD

- Asset Conditioner의 `motion: dynamic`에 `collider: mesh`를 주면 오류다. `auto`는 기준 부피(닫힌 메시면 부호 있는 사면체 부피, 아니면 V-HACD 단일 hull)에 대해 box/capsule/sphere 중 부피비 1.6 이하인 가장 작은 기본 도형을 고르고, 없으면 동적은 V-HACD hull 컴파운드, 정적은 삼각형 메시(`enhanced_edges` 켬)를 쓴다.
- V-HACD: `kmammou/v-hacd` v4.1.0(BSD-3-Clause, 헤더 전용, CPM). 라이선스 확인 후 [`THIRD_PARTY_LICENSES.md`](../../../THIRD_PARTY_LICENSES.md)에 전문 추가(별도 NOTICE 파일은 저장소에 없음). `yr_asset` 안의 한 번역 단위(`vhacd_impl.cpp`)만 구현을 포함.
- 시험(링, 릴리스): hull 8개, 부피비 1.148, 분해 558 ms. 우프실론 키트 조건화 결과([`results/conditioner/build_assets.json`](results/conditioner/build_assets.json)):

  | 에셋 | 운동 | 콜라이더 | 부피비 | 질량 | LOD 삼각형(0/1/2) |
  | :--- | :--- | :--- | ---: | ---: | :--- |
  | valve_wheel | 동적 | convex hull 8개 | 1.565 | 4.19 kg | 376 / 272 / 150 |
  | pressure_door_leaf | 동적 | box | 1.228 | 63.3 kg | 168 / 168 / 104 |
  | pressure_door_frame | 정적 | mesh + enhanced_edges | — | — | 420 / 262 / 174 |
  | terminal_console | 정적 | mesh | — | — | 124 / 124 / 124 |
  | lamp_cage | 정적 | mesh | — | — | 220 / 204 / 128 |

  밸브 휠의 부피비 1.565는 바퀴살 사이 빈 공간을 hull이 메우기 때문이다(손으로 잡는 바디라 문제 없음). 정적 메시도 auto 판정용 단일 hull을 V-HACD로 구해 0.5~2.4 s가 드는 것은 남은 비용(IMPOSSIBLE).

### 1.2 Enhanced Internal Edge Removal(`Collider.enhanced_edges`)

타일 바닥(1 m 상자 타일 8장, 이음매 위) 위를 4 m/s로 미끄러지는 상자·구, 릴리스:

| 바디 | edges | 위 방향 최대 속도 | 최대 각속도 | 수평 속도 유지 | 스텝 |
| :--- | :---: | ---: | ---: | ---: | ---: |
| box | 끔 | 2.150 m/s | 6.57 rad/s | 0.456 | 0.025 ms |
| box | **켬** | **0.016 m/s** | **0** | **0.9999** | 0.033 ms |
| sphere | 끔 | 1.468 m/s | 0.075 rad/s | 0.529 | 0.022 ms |
| sphere | **켬** | **0.0012 m/s** | 0.003 rad/s | **1.0000** | 0.036 ms |

끄면 이음매마다 튀고 속도 절반을 잃는다(내부 모서리 걸림). 켜면 사라지고 스텝은 +0.01 ms. 기본은 꺼짐(비트 동일)이고 정적 바닥·벽·조건화된 정적 메시에 켠다.

### 1.3 CCD 2계층과 오브젝트 레이어

- `RigidBody.ccd`(기본 false) = Jolt `LinearCast`. 기본은 이산 + Speculative 접점.
- 터널링(반지름 3 cm 구, 20~134 m/s, 4 cm 판, 20발): **ccd=0 17/20 통과, ccd=1 0/20**. 우프실론 v2는 문짝 두 장만 ccd=1(빠르게 닫히는 격벽).
- 오브젝트 레이어 6종(`Collider.group`: static·prop·interactable·player·ai_sensor·debris, 기존 비충돌 레이어 포함 7개 슬롯). 기본 자동 배정은 기존과 같은 충돌 결과. 매트릭스는 [문서 03](../../architecture/03-ecs-and-scene-schema.md)에 기록(잔해는 정적과만, AI 센서는 움직이는 것만). broad phase 레이어는 정적/움직임 2개 유지 → Island Sleep 그대로.

### 1.4 서브스텝 broad phase 재사용

- Jolt 충돌 스텝끼리의 재사용은 공개 API가 없어 **불가**(IMPOSSIBLE 1행).
- 케이블(서브스텝 6)에는 적용: 스텝마다 케이블 AABB(+여유)로 `bodies_in_aabb` 1회 → 서브스텝은 후보 바디만 `raycast_bodies`. 블록 위 드레이프 시험(릴리스, 접촉 42):

  | 방식 | 케이블 스텝 평균 | 후보 | 늘어남 | 블록 위 최저점 |
  | :--- | ---: | ---: | ---: | ---: |
  | 서브스텝마다 전체 광선(bp_once=0) | 0.0504~0.0560 ms | — | 0.0070 | 1.6077 |
  | **스텝당 1회(bp_once=1)** | **0.0444~0.0494 ms** | 1 | 0.0070 | 1.6077 |

  결과(접촉 수·늘어남·최저점) 동일, 비용 −8~−12 %.

### 1.5 케이블 솔버: XPBD vs Jolt SoftBody

같은 로프(24분절 2 m, 양끝 고정, 충돌 없음), 릴리스:

| 방식 | 스텝 비용 | 늘어남 | 정지 상태 입자 속도 RMS |
| :--- | ---: | ---: | ---: |
| Jolt SoftBody | 0.0025~0.0040 ms | 0.0123 | **0.0906 m/s** |
| **XPBD(서브스텝 6)** | 0.0055~0.0058 ms | 0.0126 | **0.0062 m/s**(잠들면 0) |

SoftBody가 스텝당 싸지만 정지 상태에서 15배 떨고, 엔티티 앵커를 매 스텝 고정하려면 정점 고정 + 키네마틱 갱신이 필요하며 케이블만 잠재울 수 없다 → **XPBD 채택**. 매달린 케이블(앵커 클램핑): 최대 늘어남 0.0596(분절 길이 대비, 첫 낙하 순간), 정지 RMS 0.007 m/s → 30스텝 뒤 잠듦(0).

### 1.6 케이블 미세 진동·끼임(바닥·선반 위 늘어진 케이블)

우프실론 단말기 방 플러그 케이블(늘어진 3.2 m가 바닥과 선반에 걸침)이 처음에는 잠들지 않고 rms 2.6~3.3 m/s로 떨었다. 순서대로 고친 내용(전부 시험 `XPBD cable slack lying on the floor settles and sleeps`로 재현):

| 단계 | 원인 | 고침 | 결과 |
| :--- | :--- | :--- | :--- |
| 1 | 수평으로 미끄러지는 입자의 이동 광선이 바닥에 닿지 않아 반지름만큼 가라앉음 | 이동 광선이 빗나가면 중력 방향 지지 탐침(2r 위 → 입자) | 바닥 관통 0, 잔진동 0.07 m/s |
| 2 | 접촉 뒤 접선 미끄러짐이 남음 | Coulomb 위치 마찰(정지: 접선 < μ·깊이면 되돌림, 운동: 비례 감쇠) | 바닥만 있을 때 잠듦 |
| 3 | 선반 모서리에서 Jolt가 이웃 면 법선을 주어 `hit + n·r` 밀어내기가 입자를 윗면으로 순간 이동(에너지 유입), rms 2.57 m/s. 마찰·굽힘·서브스텝 수와 무관함을 확인 | **광선을 따라 반지름 앞에서 멈추되 시작점 뒤로는 안 감** | rms **0.006 m/s**, 763스텝에 잠듦 |

최종 지표(릴리스): 최저점 0.0114 m(반지름 0.016 → 바닥 관통 없음), 10 s 뒤 rms 0.0063 m/s, 늘어남 0.0056, **763스텝에 잠듦**. 우프실론 v2 장면에서는 천장 케이블 3개가 300~600스텝, 플러그 케이블이 600스텝 안에 잠들고 1200스텝 뒤 4개 모두 잠든다.

## 2. Asset Conditioner와 해저 기지 키트

- 레시피 13종([`samples/upsilon/assets/recipes/`](../../../samples/upsilon/assets/recipes/)): 압력 격벽 프레임·문짝·볼트·유압 실린더/로드·밸브 휠·리브 패널·바닥 그레이팅·케이블 트레이·단말기 콘솔·케이블 소켓·램프 케이지·상태등 하우징. MCP `mesh.generate`(manifold CSG) → `assets/meshes/*.glb`(합계 삼각형 2,316, 생성 0.1~4.6 ms/개). lint(관통·뒤집힘·얇은 벽) 13/13 통과 — 처음 7개 실패를 파트 분할(합집합 파트 `keys_i` 등)·창 위치·받침 추가·의도된 관통 허용 목록으로 고침.
- 텍스처: `samples/upsilon/tools/gen_textures.py`(512², 리브 패널 노멀·녹 줄무늬·그레이팅·페인트, 합계 약 130 KB), 재질은 `samples/upsilon/materials/v2/`(묶음 1 회색 재질은 그대로 둠).
- 조건화: 1.1절 표. 출력은 `entity.json`(Transform 피벗·MeshRenderer·Collider·RigidBody 조각), hull일 때 `collision.glb`(`Collider.mesh`로 참조), `provenance.json`(SPDX·작성자·도구), `condition_report.json`(경로는 장면 폴더 기준 상대). 원본 glb는 다시 쓰지 않는다.
- 라이선스 허용 목록 밖(SPDX 없음·NC 등)이면 아무 파일도 쓰지 않고 오류(시험 `[c2]`).
- **대안: 절차 생성 vs CC0 다운로드 텍스처** — 절차 생성만 구현(IMPOSSIBLE). 키트 전체가 저장소 안 약 130 KB 텍스처 + 수 KB 레시피로 재생성 가능.

## 3. 기계 강체·압력 문·손 IK/HUD

- `yr_physics` 힌지·슬라이더에 위치 모터(최대 힘, 주파수). `HydraulicPiston`은 순수 함수(`rig_math`)로 실린더를 대상 방향으로 돌리고 로드를 늘린다(스키닝 없음).
- 압력 문 시퀀스(우프실론 v2, MCP `PressureDoor.command = "open"`, [`results/upsilon_door_states.json`](results/upsilon_door_states.json)): `equalizing`(증기 켬, 호박색 깜빡임) → `unlocking`(볼트 이동) → `opening`(0.215) → `open`(1.0). 끝 물리 상태: non-finite 0, 최대 속도 1.8e-6 m/s([`results/upsilon_door_physics_end.json`](results/upsilon_door_physics_end.json)).
- 1인칭 세션([`results/upsilon_fp_status_*.json`](results/), 스크립트 시점 제거 후 MCP 입력): 밸브 조준 → `hovered` → 잡기 `grabbed` → 회전 드래그 240회 → **4.3회전, `done`** → 놓고 150스텝 뒤 문 `opening` 0.916. 문이 열리면 단말기 시야선이 0 % → 100 %([`results/upsilon_door_sightline_open.json`](results/upsilon_door_sightline_open.json)).
- 손 IK: 어깨 → 팔꿈치 → 손 두 뼈 해석해, 원기둥 3개(렌더 전용, `Interactor.show_hand`). 스킨 손은 미룸(IMPOSSIBLE). HUD: 창 모드 플레이어가 화면 중앙에 점 / 펼친 손 / 주먹 레티클(헤드리스 캡처 범위 밖이라 상태는 `interact.status`로 확인).
- 비용(우프실론 v2): 기계(문·피스톤 2) 0.011~0.015 ms/스텝, 케이블 4개 깨어 있을 때 약 0.09 ms/스텝 → 잠들면 0.006 ms.

## 4. 다이제틱 단말기·MSDF·델타 세이브·케이블 렌더

- **RTT 단말기**: `DiegeticScreen` → 컴퓨트 패스가 고정폭 격자에 MSDF 글리프·스캔라인·비네트·커서를 RGBA8 텍스처에 그림. 재질 `rtt://<이름>`이 샘플. 내용(실시간 값 템플릿 포함, `refresh_hz`)이 바뀐 프레임만 디스패치. 우프실론 v2: 문 상태·밸브 회전수가 화면에 실시간 표시되고, 문이 열린 뒤 화면이 `DOOR B-2 OPEN`, `LEAVES 100%`로 바뀜([`shots/upsilon_door_sequence.jpg`](shots/upsilon_door_sequence.jpg) 6번 칸). `procedural://cube` 면 UV(v = 0 아래)에 맞춰 단말기 재질에 `uv_transform`(scale [1, −1], offset [0, 1]).
- **MSDF vs SDF**(셀 24 px, 약 10.7배 확대, 모서리 불일치 픽셀 비율): **MSDF 0.00133** vs 단일 채널 SDF 0.00860(6.5배). 아틀라스 생성 8.2 ms(런타임 1회). 시스템 폰트는 읽기만 하고 아틀라스를 커밋하지 않음.
- **델타 세이브**(`scene.save_delta`/`scene.load_delta`, 우프실론 v2 201엔티티, 문 연 뒤): 전체 저장 361,380 B → **델타 617 B**(0.17 %), 생성 5.4 ms, 적용 6.6 ms(릴리스), 왕복 결과 = 전체 저장과 동일(시험).
- **케이블 렌더**: 분절마다 반지름만큼 겹치는 `procedural://cylinder` 드로(엔티티 추가 없음, 직전 행렬로 모션 벡터 유지). 우프실론 v2 4케이블 82드로. **PLAN과 다름**: PLAN은 "세그먼트 + 관절 구 인스턴싱"이었으나 겹치는 원기둥이 굽힘 이음매를 가려 관절 구를 뺐다. 튜브 메시 업로드 대안은 미측정(IMPOSSIBLE).

## 5. 실사 마감(젖음·녹·결로)

- 새 셰이더 경로 없이: 리브 패널 노멀·리벳 + 녹 줄무늬 알베도/러프니스(절차 텍스처), 바닥 그레이팅 금속, 문 페인트 재질(무광 밝은 회색, 금속 0)과 위험 줄무늬. 기존 `Decal` 9개: 결로 줄무늬 3(`water_stain`, 러프니스 0.12로 젖은 광택), 녹물 흐름 2(녹색 `stain_color`), 바닥 때 4(`grime`).
- 조명: `SkyAtmosphere{ibl_intensity 0.1, sky_intensity 0}`로 실내 IBL을 눌러 어둡게 하고, 복도등 420 lm 차가운 색 + 문 앞 빛 웅덩이 2400 lm + 밸브 강조 140 lm + 단말기 700 lm.
- 청색 캐스트: 입구 화면 평균 채도 0.565 → 0.514 → **0.468**(복도등 색 (0.8, 0.88, 1.0)로 조정).

## 6. 시선 설계(5원칙)와 디버그 뷰

- 디버그 뷰(`PostProcessVolume.debug_view`, 톤맵 끝): 1 = L\* 흑백(Value Check), 2 = 채도 히트맵(smoothstep(0.02, 0.12, max) 가중 — 어두운 픽셀의 HSV 채도 과장 억제), 3 = L\* 5단 존. 0이면 기존 출력과 비트 동일.
- 분석 도구 [`tools/gaze_check.py`](tools/gaze_check.py): `level.sightline`의 `screen_rect`(이번 항목에서 추가)로 목표 영역을 잡고 목표 vs 주변 띠·화면 전체의 L\*·Weber 대비·채도·채도 순위·휘도 백분위를 계산. [`results/gaze_metrics.json`](results/gaze_metrics.json)

  | 시점 → 목표 | v1(묶음 1) 화면 대비 L\* / 휘도 백분위 | **v2** 화면 대비 L\* / 휘도 백분위 | v2 목표·주변 채도 |
  | :--- | :---: | :---: | :---: |
  | 입구 → 압력 문 | +6.8 / 0.769 | **+34.8 / 0.995** | 0.36 / 0.20 |
  | 입구 → 상태등 | — | **+50.2 / 0.999** | **0.52 / 0.20**(채도 순위 1.0) |
  | 문 앞 → 문 | +11.8 / 0.896 | **+22.1 / 0.830** | 0.24 / 0.23 |
  | 문 앞 → 밸브 | — | −10.5 / 0.427(미달) | 채도 순위 0.97 |
  | 단말기 방 → 단말기 | +30.7 / 0.993 | **+35.8 / 0.996** | 0.60 / 0.37 |

  5원칙: ① 휘도 대비 — 입구 화면의 96 %가 L\* < 20이고 문만 밝다 ② 유도선·프레이밍 — 천장 케이블 트레이·파이프가 문으로 수렴, 원형 격벽 프레임 ③ 채도 — 저채도 강철 위 빨강/호박/초록 상태등 ④ 랜드마크 실루엣 — 원형 압력 문·빨간 밸브 휠 ⑤ 움직임·소리 — 깜빡임·증기·쉭 소리. 시야선: 문 닫힘 → 단말기 0 %(가림체 `LeafB`), 열림 100 %.
- 미달: 밸브의 휘도 우위(어두운 빨강 페인트). 색 단서(채도 순위 0.97)로 대체하고 IMPOSSIBLE에 기록.
- 캡처: [`shots/upsilon_before_after.jpg`](shots/upsilon_before_after.jpg)(v1 vs v2 세 시점), [`shots/upsilon_door_sequence.jpg`](shots/upsilon_door_sequence.jpg), [`shots/upsilon_first_person.jpg`](shots/upsilon_first_person.jpg), [`shots/upsilon_gaze_views.jpg`](shots/upsilon_gaze_views.jpg)(디버그 뷰 1~3).

## 7. 프레임 시간

perf_gate(1080p, 워밍업 600 + 300프레임, 3회 중앙값, 검증 레이어 켬), 기준 `eadd0f9` 릴리스와 새 릴리스를 번갈아 두 번(조용한 상태):

| 장면 · 카메라 | 측정 | 새 p50 | 기준 p50 | 새 p99 | 기준 p99 | 새 / 기준 힙 할당 p50 |
| :--- | :---: | ---: | ---: | ---: | ---: | ---: |
| 경로 D D12 · player | 1 | **13.61 ms** | 13.65 ms | 15.95 ms | 16.02 ms | 5,286 / 6,346 |
| 경로 D D12 · review_cam | 1 | **14.00 ms** | 13.79 ms | 16.01 ms | 15.81 ms | 5,286 / 6,346 |
| 경로 D D12 · player | 2 | **13.55 ms** | 13.61 ms | 15.40 ms | 15.19 ms | 5,286 / 6,346 |
| 경로 D D12 · review_cam | 2 | **13.42 ms** | 13.37 ms | 15.04 ms | 15.49 ms | 5,286 / 6,346 |
| 우프실론 그레이박스(묶음 1) · Player | 1 | 3.66 ms | 3.73 ms | 4.79 ms | 5.20 ms | 2,054 / 2,166 |
| **우프실론 v2** · Player | 1 | **4.67 ms** | — | 6.57 ms | — | 8,063 |

- 경로 D p50 차이 −0.06~+0.21 ms, 같은 카메라 두 측정 사이 흔들림(0.58 ms)보다 작다 → 측정 잡음. 모든 사례 perf_gate 통과(p99 예산 25 ms, p99/p50 ≤ 1.18, 정상 상태 새 파이프라인 0, 검증 오류 0). [`results/perf_gate_pathd_{new,base}_r{1,2}.json`](results/)
- 프레임당 힙 할당은 기준보다 **−1,060**(경로 D)·−112(그레이박스) 줄었다. 재질 캐시 키·텍스처 키 할당을 없앤 덕(9절). 렌더 결과는 비트 동일.
- 우프실론 v2(엔티티 198, 동적 바디 7, 케이블 4, 단말기 1, 증기 파티클 2, 점광 8, 데칼 9): p50 4.67 ms, 자체 예산(p50 15 ms, p99 25 ms, 힙 할당 p99 9,000) 통과. [`results/perf_gate_upsilon_v2.json`](results/perf_gate_upsilon_v2.json), 예산 [`tools/upsilon_v2_budget.json`](tools/upsilon_v2_budget.json)
- 새 GPU 비용은 기능을 켠 장면에만 있다: 단말기 컴퓨트(내용이 바뀐 프레임만), 케이블 원기둥 82드로, 디버그 뷰(켰을 때만 톤맵 분기). 끈 장면은 셰이더 분기·패스가 없어 0(비트 동일 시험).

## 8. 테스트

- 새 시험(헤드리스, 릴리스·디버그 모두 통과): `yr_physics_audio_tests "[c2]"` 9건(레이어 매트릭스, CCD 2계층, 내부 모서리, 케이블 매달림·드레이프·바닥 슬랙, 압력 문 시퀀스, 리그 수학, SoftBody 비교), `yr_asset_tests "[c2]"` 4건(라이선스·동적 메시 거부, V-HACD 링, MSDF 모서리, 아틀라스), `yr_core_ecs_tests "[c2]"` 2건(새 컴포넌트 왕복, 델타 세이브). 기존 시험 기대값 2건 갱신: 절차 프리셋 개수 7 → 8(`steam` 추가, `test_audio_procedural`·`test_audio_tools`).
- 전체 디버그(`scripts/build.ps1 -Preset windows-msvc-debug -Test`): 첫 실행 **861건 중 807건 통과**. 실패 54건 중 53건은 이 작업 트리에 `sdk/ts/node_modules`(tsc·esbuild)가 없어 스크립트가 컴파일되지 않은 환경 문제였고(스크립트 엔진·장면 로드 시험), 1건은 위 프리셋 개수 기대값이었다. `npm ci`(잠금 파일 그대로)와 기대값 수정 뒤 `ctest --rerun-failed`로 **54건 모두 통과** → 861/861. 묶음 1에서 기존 실패였던 지형 G-Buffer 2.0 ms 예산 시험도 이번 실행에서는 통과했다.
- 런타임(GPU) 통합 시험은 새로 넣지 않았다. 단말기·기계·케이블의 런타임 경로는 MCP 세션 도구(`tools/upsilon_v2_shots.py`)와 perf_gate로 확인했다(남은 문제).

## 9. 측정 중 문제

- **힙 할당 회귀(찾아서 고침)**: 경로 D D12 프레임당 힙 할당 p50이 기준 6,346 → 6,510(+164). 원인: 이번 항목의 재질 텍스처 로더가 `rtt://` 접두사를 보려고 텍스처 슬롯마다 경로를 UTF-8 문자열로 복사. 네이티브 문자열에서 바로 비교하도록 고쳐 **6,346**(기준과 같음).
- **우프실론 v2 힙 할당 17,958/프레임(예산 9,000 초과, 고침)**: 컴포넌트를 하나씩 지우며 재니 `MeshRenderer`만 남았다(지우면 1,133). glb 파트마다 부르는 `apply_material_file`이 매번 캐시 키 문자열을 새로 만들고(장면 폴더 UTF-8 변환 + 연결), 텍스처 슬롯마다 `texture_cache_key`가 정규화 경로 문자열을 3~5번 할당했다. 재질 키를 재사용 버퍼로 만들고(장면 폴더가 바뀔 때만 변환), 프레임 안 같은 텍스처는 네이티브 경로 메모로 답하게 해 **8,063**. 남은 할당은 파트(드로)마다 `DrawBatcher`·드로 목록이 만드는 기존 구조 비용이다. 렌더 결과는 같다(비트 동일 시험).
- **v2 생성기가 v1 재질을 덮어씀**: 처음 v2 재질을 v1과 같은 `materials/`에 써서 묶음 1 재질 4개(crate·floor_grate·hull_panel·valve_red)가 바뀌었다. `materials/v2/`로 분리하고 v1 재질을 되돌린 뒤 v1 "전" 캡처와 지표를 다시 찍었다(위 표의 v1 값).
- **경로 D 측정 에셋**: 묶음 1과 같이 작업 트리 안 git 제외 폴더에서 체인을 다시 돌려 에셋을 만들고 측정 뒤 삭제. 체인이 장면 d7~d12를 다시 저장하면서 새 선택 필드가 들어가므로, 기준 비교는 커밋된 `forest_cabin_d12.yun.scene.json`으로 하고 다시 저장된 장면 파일은 되돌렸다.

## 10. PLAN과 다른 점·남은 문제

- PLAN과 다른 점: 케이블 렌더의 관절 구 인스턴싱을 빼고 겹치는 원기둥 드로로(4절), 케이블 솔버 대안은 강체 사슬 대신 코디네이터 기준대로 Jolt SoftBody와 비교(1.5절), 오브젝트 레이어는 6종 + 기존 비충돌 레이어(1.3절), 출처 장부는 `ASSET_SOURCES.md` 대신 에셋마다 `*.provenance.json` 사이드카.
- 남은 문제: 밸브 휘도 우위 미달(색 단서로 대체), 스킨 손 모델 없음(원기둥 팔), 케이블은 렌더 전용(다른 바디와 양방향 결합 없음), 정적 메시 조건화의 V-HACD 기준 부피 비용(0.5~2.4 s), 단말기·기계·케이블 런타임 경로의 GPU 통합 시험 없음(MCP 세션으로만 확인), 튜브 메시·CPU 래스터·CC0 텍스처 대안 미측정. 자세한 근거는 [`IMPOSSIBLE.md`](IMPOSSIBLE.md).
- 재현: 키트 `python -P samples/upsilon/tools/build_assets.py` → 텍스처 `gen_textures.py` → 장면 `gen_upsilon_v2.py`, 캡처 `python -P docs/experiments/phase_c2/tools/upsilon_v2_shots.py` → `gaze_check.py` → `make_sheet.py`, 비트 동일 `tools/bit_identity.py --base <기준 exe>`, 프레임 시간 `python -P scripts/perf_gate.py docs/experiments/phase_c2/tools/upsilon_v2_budget.json --runs 3`.
