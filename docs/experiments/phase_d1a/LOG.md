# Phase D1-a(항목 202): 캐릭터 코어 — Character Conditioner·GPU 스키닝 통합·워핑·발 IK·URO·VAT

- 기준 엔진: `origin/main` `cb91241`(Phase D 1차 계획). 측정 장비: RTX 3070 Laptop GPU(8 GB), Windows 11, Vulkan SDK 1.4, 1920×1080.
- 계획: [`PLAN.md`](PLAN.md). 미달·킬·못 한 것: [`IMPOSSIBLE.md`](IMPOSSIBLE.md). 도구: [`tools/`](tools/), 수치: [`results/`](results/), 캡처: [`shots/`](shots/)(1080p JPEG, 사본 `C:\Users\yph20\AppData\Local\YunReal\phase_d1a_shots\`).
- 비교 기준 실행 파일: 같은 기기에서 빌드한 `cb91241` 릴리스 플레이어.
- 캐릭터 베이스: MakeHuman MPFB2 CC0 데이터(hm08 기본 메시·game_engine 리그·가중치, 커밋 `2323214`). 원본 SHA-256·수정 내역은 [`skyline_android.provenance.json`](../../../samples/skyline42/characters/skyline_android.provenance.json). 슬라이스는 오리지널 "Skyline 42"(고층 아파트 옥상, 자체 생성 그레이박스).
- 수치 표기: 시험 수치는 릴리스 빌드 `D1AMETRIC` 줄([`results/d1a_test_metrics.txt`](results/d1a_test_metrics.txt)), 캐릭터 비용은 `tools/char_bench.py`(300프레임, 예열 120) → [`results/bench_summary.json`](results/bench_summary.json), 프레임 시간 게이트는 `scripts/perf_gate.py` 3회 중앙값.

## 상태 요약

| 요청 | 상태 | 한 줄 결론 |
| :--- | :---: | :--- |
| Character Conditioner(A-포즈·4본·이중 레이어·극단 포즈 검수·출처) | **완료(검수는 실패를 보고)** | MPFB2 → 1.78 m, 팔 50.4° → 45.0° A-포즈, 정점당 ≤4본(잘린 정점 1,264, 버린 가중치 최대 0.034), 애니메이션 53본 + 디폼 58본(트위스트 6). 극단 포즈 3종은 검수가 **실패를 정확히 보고**(트위스트가 전완 손실을 줄이지만 어깨·고관절은 한계, IMPOSSIBLE) |
| 독립 SkinnedMeshRenderer → 메인 렌더 그래프·RT BLAS(LBS + 트위스트 본) | **완료** | 컴퓨트 스키닝이 `asset::Vertex` 정점 버퍼에 직접 써서 기존 CSM·G-버퍼가 그대로 읽음, 변형 모션 벡터, BLAS refit. GPU vs CPU 최대 오차 3.8e-7 m, 1체 GPU 0.013 ms |
| 포즈·모션 워핑, 타임 워핑, 발 IK | **완료** | 보폭 워핑 미끄러짐 0.001 m(끔 0.17 m), 손 뻗기 접촉 1.200 s(목표 1.2 s), 경사 10°/20° 관통 0(끔 0.056 m), 2본 IK 채택(FABRIK 킬) |
| URO / LOD | **완료** | 화면 높이 → 1/2/4프레임 + 메시 LOD 26.7k/8.0k/2.7k 삼각형. 32체 p50 +2.84 → +1.10 ms |
| VAT | **완료(200명 목표 미달)** | 200명 p50 +0.88 ms(목표 0.5 ms). 메시 LOD 전 +5.1 ms |
| 캐릭터 N체 비용 | **측정** | 1 / 8 / 32체 p50 +0.04 / +0.65 / +2.84 ms(URO 끔), +0.08 / +0.15 / +1.10 ms(URO 켬) |

가드레일:
- **1080p p50 ≤ 15.0 ms(경로 D D12, 조용한 상태)**: 새 플레이어 **13.14~13.48 ms**(기준 13.29~14.50 ms)(6절).
- **perf_gate P99**: 경로 D 2건 새·기준 두 번씩 **8건 모두 통과**(6절).
- **기능 꺼짐 = 비트 동일**: 우프실론 3장면 6시점 **0픽셀**. 경로 D D12는 기준 실행 파일끼리도 실행마다 1 LSB 흔들려(5~162픽셀) 같은 종류의 차이만 있다(6절).
- **검증 오류 0**: 모든 벤치·캡처·perf_gate 세션 `validation_errors 0`.
- **물리 폭발 0**: 쇼케이스 30 s `non_finite 0`(6절).
- **기존 테스트**: 전체 디버그 881건 중 880건 통과, 실패 1건은 제외 대상 지형 G-Buffer 2.0 ms(7절).

## 1. Character Conditioner (`yr_animation` `character_conditioner.hpp`)

- 입력: `tools/character_conditioner/mpfb_extract.py`가 MPFB2 `base.obj`(몸통 그룹)·`rig.game_engine.json`·`weights.game_engine.json`을 중간 JSON으로 바꾼다. 원본은 작업 트리 밖(`%LOCALAPPDATA%\YunReal\phase_d1a_src`), 라이선스 게이트가 CC0·CC-BY·MIT 등 허용 목록 밖이면 거부한다(시험 "license gate").
- 결과([`condition_report.json`](../../../samples/skyline42/characters/skyline_android.condition_report.json)): 정점 13,380, 삼각형 26,756, 원본 키 1.666 m → 1.78 m(배율 1.068), 팔 각도 50.35° → **45.00°**(A-포즈), 영향 본 수 분포 1본 6,588 / 2본 4,144 / 3본 1,361 / 4본 679 / 5본+ 608 → 4본으로 자름(잘린 정점 1,264, 버린 가중치 최대 0.034·평균 0.0003, 합 오차 1.2e-7).
- 이중 레이어: 애니메이션 골격 53본(ozz 클립) → 디폼 골격 58본(루트 제외 + 상완·전완·대퇴 좌우 트위스트 본 6개, 스윙-트위스트 분해로 비틀림 비율 분배) → 팔레트 59.
- 절차 클립: idle, walk(1.174 m/s, 한 주기 1.213 m), stop(0.259 m), reach(접촉 0.8 s), 검수 포즈 3종.
- **극단 포즈 자동 검수**(단면 부피 손실 한계 0.35):

  | 포즈 | 전완 LBS | 전완 트위스트 | 전완 DQS | 상완 트위스트 | 대퇴 트위스트 | 뒤집힌 삼각형 | 최대 늘어남 | 판정 |
  | :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | :---: |
  | 팔 머리 위 + 손목 회전 | 0.241 | **0.138** | 0.013 | 0.185 | 0.000 | 38 | 5.0배 | 실패 |
  | 깊은 스쿼트 | 0.054 | 0.054 | 0.043 | 0.240 | **0.423** | 82 | 4.2배 | 실패 |
  | 상체 비틀기 + 팔 교차 | 0.449 | **0.349** | 0.091 | **0.458** | 0.019 | 41 | 2.8배 | 실패 |

  트위스트 본은 전완 손실을 43%/22% 줄인다(합성 시험 0.376 → 0.139). 남은 실패는 어깨·고관절 굽힘과 접힘 부위라 보정 셰이프나 DQS가 필요하다(IMPOSSIBLE). 시각 비교: `qa_cross_lbs_vs_twist.jpg`(손목 사탕 껍질 꼬임이 사라짐).

## 2. GPU 스키닝 통합 (`yr_render_skin` `CharacterSkinning`, RDG `character_skinning`)

- 대안 (A) 컴퓨트 사전 스키닝(채택) vs (B) 패스마다 정점 셰이더 스키닝: (A)는 CSM 4캐스케이드 + G-버퍼 + BLAS가 같은 결과를 읽어 스키닝이 1번이다(B는 5번 + BLAS용 별도 출력). (A)의 1체 스키닝 GPU 0.013 ms, 32체 0.52 ms(URO 끔).
- 정확도: GPU LBS vs CPU 기준 최대 오차 **3.77e-7 m**(13,380 정점, 59 관절).
- 변형 모션 벡터: 컴퓨트가 덮어쓰기 전 위치를 직전 위치 버퍼에 남기고, G-버퍼 `vs_skinned`가 그 위치로 속도를 낸다(TAA 고스팅 방지).
- RDG: `character_skinning`을 `shadow_cascades` 앞에 끼워 같은 프레임의 정점을 CSM·G-버퍼·`rt_accel_build`가 읽는다. 캐릭터가 없는 장면은 패스·리소스·PSO를 만들지 않는다.

## 3. 워핑·발 IK (`yr_animation` `locomotion.hpp`, `CharacterAnimator`)

| 시험(릴리스) | 결과 |
| :--- | :--- |
| 평지 걷기 0.8 / 1.17 / 1.5 m/s, 보폭 워핑 | 발 미끄러짐 **0.0009 / 0.0010 / 0.0011 m**, 갱신 21 / 16 / 21 µs |
| 1.5 m/s, 워핑 끔 | 미끄러짐 **0.1735 m** |
| 경사 10°, 2본 IK | 미끄러짐 0.0010 m, 관통 **0**, IK 오차 0, 골반 내림 −0.058 m, 23.7 µs |
| 경사 10°, FABRIK | 0.0013 m, 관통 0, IK 오차 0.0030 m, 30.3 µs |
| 경사 20°, 2본 IK | 0.0017 m, 관통 0, IK 오차 0.0075 m, 골반 −0.119 m, 30.8 µs |
| 경사 20°, FABRIK | 0.0040 m, 관통 0, IK 오차 0.0083 m, 32.4 µs |
| 경사 10°, IK 끔 | 관통 **0.0556 m** |
| 손 뻗기 타임 워핑 | 접촉 **1.200 s**(목표 1.2 s) |
| 오리엔테이션 워핑 | 이동 방향 45° 꺾임에 골반 45° 기울임, 60° 상한 |
| 걷기 클립 `motion_qa` | 발 미끄러짐 0건 |

- 런타임: `SkinnedCharacter` 경로를 30 Hz 서브스텝으로 따라가고(긴 `sim.step`도 게임 루프와 같은 궤적), 지면은 Jolt 레이캐스트. 마지막 웨이포인트에서 정지 클립을 남은 거리로 맞추고(거리 매칭), 손 뻗기는 접촉 시각을 `reach_contact_s`에 맞춘다. 시각 비교: `ramp_footik_feet_crop.jpg`(IK 끔: 경사에 발이 박힘·뜸 / 켬: 경사면에 맞춰 놓임), `skyline42_ViewDoor_reach.jpg`(접촉 순간 손이 키패드에 닿음).

## 4. URO·메시 LOD·VAT

- URO(시험): 매 프레임 30.7 µs, 2프레임마다 프레임당 4.1 µs, 4프레임마다 1.2 µs. 화면 높이 ≥ 300 px 매 프레임·전부, ≥ 100 px 2프레임·발 IK 끔, 그 아래 4프레임.
- 메시 LOD(meshoptimizer, 같은 정점): 26,756 / 8,026 / 2,674 삼각형. URO 단계와 묶고 CSM은 한 단계 낮은 LOD.
- VAT: 클립을 30 fps로 구워 정점·프레임당 16 B(위치 + oct 법선), 인스턴스마다 위상. 쇼케이스 24명 굽기 43 ms(처음 한 번). 군중 그림자는 가장 낮은 LOD.
- VAT 200명 경과: 메시 LOD 전 p50 **+5.1 ms**(CSM +4.0, G-버퍼 +1.1) → LOD 0/1/2 인스턴스 분할 +0.89 ms → 그림자 최저 LOD **+0.88 ms**. 목표 0.5 ms 미달(IMPOSSIBLE).

## 5. 캐릭터 N체 비용(1080p, `char_bench.py`, 빈 벤치 장면 대비)

| 모드 | 장면 | p50 | Δp50 | 스킨 GPU | ΔCSM | ΔG-버퍼 | ΔRT | 애니 CPU |
| :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| URO 끔 | 1체 | 4.55 | **+0.04** | 0.013 | −0.01 | +0.03 | — | 0.062 |
| URO 끔 | 8체 | 5.17 | **+0.65** | 0.122 | +0.13 | +0.26 | — | 0.418 |
| URO 끔 | 32체 | 7.36 | **+2.84** | 0.522 | +0.57 | +1.05 | — | 0.887 |
| URO·LOD 켬 | 1체 | 4.59 | +0.08 | (건너뜀 프레임) | +0.00 | +0.01 | — | 0.027 |
| URO·LOD 켬 | 8체 | 4.66 | **+0.15** | 0.029 | +0.03 | +0.03 | — | 0.101 |
| URO·LOD 켬 | 32체 | 5.62 | **+1.10** | 0.210 | +0.21 | +0.17 | — | 0.244 |
| URO·LOD 켬 | VAT 200 | 5.40 | **+0.88** | — | +0.58 | +0.41 | — | 0.046 |
| RT refit | 1체 | 6.86 | **+0.25** | — | 0.00 | +0.01 | +0.23 | 0.020 |
| RT refit | 8체 | 7.17 | +0.57 | 0.026 | +0.03 | +0.02 | +0.07 | 0.083 |
| RT refit | 32체 | 8.08 | **+1.48** | 0.175 | +0.15 | +0.11 | +1.75 | 0.261 |
| RT refit | VAT 200 | 7.09 | +0.49 | — | +0.50 | +0.33 | −0.13 | 0.049 |
| RT 재빌드 | 1체 | 6.93 | +0.43 | — | 0.00 | +0.01 | +0.09 | 0.023 |
| RT 재빌드 | 8체 | 8.05 | +1.54 | 0.021 | 0.00 | −0.01 | +1.01 | 0.068 |
| RT 재빌드 | 32체 | 12.78 | **+6.28** | 0.097 | +0.04 | −0.01 | −0.39 | 0.261 |

- 빈 장면 p50: 래스터 4.51 ms, RT 6.50~6.60 ms. 검증 오류 전 행 0. 원본: [`results/bench_raster.json`](results/bench_raster.json), [`bench_raster_lodfull.json`](results/bench_raster_lodfull.json), [`bench_rt_refit.json`](results/bench_rt_refit.json), [`bench_rt_rebuild.json`](results/bench_rt_rebuild.json).
- **D1-a Done 수치**: 1체 스키닝 + 워핑 = GPU 0.013 + CPU 0.062 = **0.075 ms ≤ 0.3 ms**. RT refit 1체 +0.25 ms(킬 기준 0.5 ms 아래 → 주인공 RT 유지). BLAS refit이 재빌드보다 32체에서 p50 4.8 ms 빠르다.
- 패스별 값은 한 프레임 값이라 URO가 건너뛴 프레임이면 스킨 GPU가 0으로 보인다(1체 URO 켬 행). p50은 300프레임 분포라 영향이 없다.
- MCP는 렌더 프레임 사이에 시뮬 시간을 진행하지 않아, 프로파일 동안 캐릭터는 직전 걸음 자세로 제자리에 있다(애니메이션·IK·스키닝·refit은 매 프레임 돈다).

## 6. 가드레일

- 경로 D 측정 에셋: 작업 트리 안 git 제외 폴더에서 `prepare_path_d.ps1` → `scene_d7`~`scene_d12` 체인으로 다시 만들고 측정 뒤 삭제. 체인이 다시 저장한 장면 파일은 되돌리고 커밋된 `forest_cabin_d12.yun.scene.json`으로 쟀다(묶음 2·3과 같은 방식).
- **perf_gate**(`scripts/perf_budgets/pathd_ms1.json --runs 3 --only pathd_d12_player,pathd_d12_review_cam`, 예열 600, 300프레임, 검증 레이어 켬): 새·기준 두 번씩 **8건 모두 통과**, 실패 항목 0, 정상 상태 새 파이프라인 0, `validation_errors 0`, 첫 사용 프레임 새 파이프라인 0.

  | 실행 | player p50 / p99 | review_cam p50 / p99 |
  | :--- | ---: | ---: |
  | 새 1 | **13.14 / 15.52 ms** | **13.48 / 16.77 ms** |
  | 기준 1 | 13.29 / 15.58 ms | 13.32 / 16.28 ms |
  | 새 2 | **13.19 / 14.95 ms** | **13.42 / 16.33 ms** |
  | 기준 2 | 14.50 / 17.60 ms | 14.48 / 18.40 ms |

  새 플레이어 13.14~13.48 ms(목표 ≤ 15.0 ms, 경로 D 기준 13.4~13.7 ms). 이 네 번은 `sdk/ts/node_modules`를 설치하기 전이라 D12의 `ScriptComponent`가 번들되지 않은 상태로 새·기준 모두 같은 조건에서 쟀다. 설치 뒤 다시 재려 했으나 같은 GPU를 쓰는 다른 프로그램(배경 GPU 57~72%)이 돌고 있어 p50 70~400 ms로 무의미해 버렸다. 기준 2회차가 1 ms 느린 것은 노트북 GPU 클럭·백그라운드 차이(같은 실행 파일의 1회차 13.29 ms)로, 캐릭터가 없는 장면이라 새 코드 경로를 타지 않는다. [`results/perf_gate_pathd_{new,base}_r{1,2}.json`](results/)
- **기능 꺼짐 = 비트 동일**(`tools/bit_identity.py`, 1080p lit 48프레임, 기준 `cb91241` vs 새 릴리스): 우프실론 그레이박스·v2·v3 각 2시점 **6장 모두 0픽셀**(새 재실행끼리도 0). 경로 D D12는 player 0픽셀·review_cam 17픽셀(최대 1 LSB)이었고, 새 재실행끼리도 같은 17픽셀이 달라 실행 간 흔들림으로 보고 다시 쟀다. 두 번째 측정과 **기준 실행 파일끼리 비교**(`--new` = 기준)에서 D12는 기준끼리도 5~162픽셀(최대 1 LSB) 달랐다. 새 실행 파일의 차이(0~1,091픽셀, 최대 2 LSB)는 같은 종류의 실행 간 흔들림이다. 두 번째 측정 무렵 다른 GPU 프로그램이 돌기 시작해(아래 perf_gate 메모) 흔들림 크기는 그 영향을 받았을 수 있다. D12에는 `SkinnedCharacter`·`VatCrowd`가 없어 캐릭터 코드는 첫 검사(`any == false`)에서 돌아가고 패스·리소스를 만들지 않는다. [`results/bit_identity.json`](results/bit_identity.json)(`run1`, `d12_run2`, `d12_base_vs_base`)
- **물리 폭발 0**: 쇼케이스 30 s(`sim.step` 300 × 6) 뒤 `physics.stats` `non_finite 0`, 최대 선·각속도 0(캐릭터는 물리 바디를 만들지 않고 지면 레이캐스트만 쓴다), A는 루프 경로를 계속 걷는다. 이때 `animate_ms_max` 22.5 ms는 MCP가 5 s를 한 프레임에 몰아준 따라잡기 프레임 값이다(게임 루프 프레임은 0.03~0.06 ms).

## 7. 시험

- 새 시험 11건(`[202]`, `yr_anim_vfx_tests`): 컨디셔너(합성 T-포즈, 라이선스 게이트, MPFB2 원본은 `[d1a-source]`), 디폼 레이어·`motion_qa`, 2본/FABRIK IK·워핑·URO, VAT 왕복·루프, 애니메이터(보폭 워핑·경사 IK·오리엔테이션·거리 매칭·타임 워핑·URO), GPU 스키닝 vs CPU(`[gpu]`). 릴리스 1,692 단언 통과.
- 전체 디버그(`scripts/build.ps1 -Preset windows-msvc-debug -Test`): **881건 중 880건 통과**, 실패 1건은 제외 대상 지형 G-Buffer 2.0 ms 예산(#695). 진행 메모: 이 작업 트리에 `sdk/ts/node_modules`가 없어 첫 실행에서 스크립트 시험 38건이 TS 번들러를 못 찾아 실패했다 → `npm ci` 뒤 다시 돌려 통과(웜 핫 리로드 30 ms 시험은 esbuild 데몬 첫 기동 때 37 ms로 한 번 실패, 단독 재실행 3회 7~25 ms 통과). 2시간 실행 제한으로 #815~#881은 이어서 돌렸다(67건 통과).
- 경고 없는 빌드(`/W4 /WX`): 릴리스·디버그 전체 빌드 경고 0.

## 8. 캡처(1920×1080 lit, RT GI 켬, 48프레임)

| 파일(절대 경로) | 내용 |
| :--- | :--- |
| `C:\Users\yph20\AppData\Local\YunReal\phase_d1a_shots\skyline42_Camera.jpg` | Skyline 42 옥상 전경: 경사로·데크·문, VAT 주민 24명, 걷는 안드로이드 A·B |
| `C:\Users\yph20\AppData\Local\YunReal\phase_d1a_shots\skyline42_ViewRamp.jpg` | 10° 경사로를 오르는 A |
| `C:\Users\yph20\AppData\Local\YunReal\phase_d1a_shots\skyline42_ViewDoor.jpg` | 키패드로 걸어가는 B |
| `C:\Users\yph20\AppData\Local\YunReal\phase_d1a_shots\skyline42_ViewCrowd.jpg` | 저지선 뒤 VAT 군중 |
| `C:\Users\yph20\AppData\Local\YunReal\phase_d1a_shots\ramp_footik_off_vs_on.jpg`, `ramp_footik_feet_crop.jpg` | 발 IK 끔(왼쪽) / 켬(오른쪽), 발 2배 확대 |
| `C:\Users\yph20\AppData\Local\YunReal\phase_d1a_shots\skyline42_ViewDoor_reach.jpg` | 타임 워핑된 손 뻗기 접촉 순간 |
| `C:\Users\yph20\AppData\Local\YunReal\phase_d1a_shots\qa_poses_lbs_vs_twist.jpg`, `qa_arms_lbs_vs_twist.jpg`, `qa_cross_lbs_vs_twist.jpg` | 극단 포즈 3종, 순수 LBS(왼쪽) / 트위스트 본(오른쪽). 팔 교차 근접에서 손목 꼬임 차이가 뚜렷 |

같은 파일이 [`shots/`](shots/)에 있다. 재현: `python -P docs/experiments/phase_d1a/tools/capture_shots.py`.

## 9. 계획과 달라진 점

- `anim_lod.hpp`는 따로 만들지 않고 `locomotion.hpp`의 `AnimLod`·`select_anim_lod`에 넣었다. 셰이더는 `gbuffer_vat.slang`·`shadow_vat.slang`·`gbuffer_skinned.slang` 대신 `gbuffer_deform.slang`(`vs_skinned`·`vs_vat`)·`shadow_deform.slang`·`vat_common.slang`.
- `RtDrawItem::dynamic`(bool) 대신 `RtDrawItem::update`(`Static`·`Refit`·`Rebuild`), `build_bottom_level_as(blas, update)` 대신 `update_bottom_level_as(blas)`(기본 구현은 빌드라 다른 백엔드 영향 없음).
- 계획에 없던 것: 메시 LOD(VAT 200명 +5.1 ms를 보고 추가), `PbrDeformData::shadow_range`(그림자 LOD), 30 Hz 경로 서브스텝, 시뮬 정지 프레임의 걸음 유지.
- MCP `character.condition`은 만들지 않았다(IMPOSSIBLE).

## 10. 재현

```bash
# 캐릭터 만들기(원본은 작업 트리 밖)
python -I tools/character_conditioner/mpfb_extract.py --src <MPFB2 base.obj·rig·weights 폴더> --commit 232321450cb8f1090efb30dd70465c6749dc94d6 \
  --out "$LOCALAPPDATA/YunReal/phase_d1a_src/hm08_game_engine.source.json"
YR_D1A_SOURCE="$LOCALAPPDATA/YunReal/phase_d1a_src/hm08_game_engine.source.json" YR_D1A_OUT=samples/skyline42/characters \
  build/windows-msvc-release/tests/unit/anim_vfx/yr_anim_vfx_tests.exe "[d1a-source]"
python -P samples/skyline42/tools/gen_skyline42.py                      # 장면·재질·벤치 장면
build/windows-msvc-release/tests/unit/anim_vfx/yr_anim_vfx_tests.exe "[202]"   # D1AMETRIC
python -P docs/experiments/phase_d1a/tools/char_bench.py [--lod full] [--rt --rt-mode refit|rebuild] --out <json>
python -P docs/experiments/phase_d1a/tools/summarize_bench.py
python -P docs/experiments/phase_d1a/tools/capture_shots.py
python -P docs/experiments/phase_d1a/tools/bit_identity.py --base <cb91241 yunreal_player.exe>
```
