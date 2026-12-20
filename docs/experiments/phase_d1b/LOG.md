# Phase D1-b(항목 204) — 연체·얼굴: 자체 XPBD 사면체 소프트바디, NeDO 비교

- 기준 `origin/main` `9da5166`, 계획 [PLAN.md](PLAN.md). 미달·킬·못 한 것은 [IMPOSSIBLE.md](IMPOSSIBLE.md).
- 수치 출처: 릴리스 시험 `D1BMETRIC` 줄([`results/d1b_metrics.txt`](results/d1b_metrics.txt)), NeDO 비교 [`results/nedo_compare.json`](results/nedo_compare.json), 런타임 비용 `tools/soft_bench.py` → [`results/soft_bench.json`](results/soft_bench.json), 비트 동일 [`results/bit_identity.json`](results/bit_identity.json), perf_gate [`results/perf_gate_pathd_*`](results/).
- 측정 환경: RTX 3070 Laptop. **같은 GPU를 다른 워커가 함께 써서**(nvidia-smi 사용률 0~97%가 측정 중에 바뀜) GPU 시간과 프레임 p50이 크게 흔들렸다. 판정에는 구성 요소 비용(CPU 솔버 ms, 디스패치별 GPU 타임스탬프)과 유휴 구간 값을 쓰고, 흔들린 값은 그대로 병기한다.

## 1. 결론

| 항목 | 결과 |
| :--- | :--- |
| XPBD 사면체 소프트바디(채택) | 부위당 사면체 198개, **4서브스텝 평균 34~55 µs**(목표 0.1~0.2 ms 이하). 걷기·회전·3 Hz 흔들기·팔꿈치 굽힘·정지 시나리오 서브스텝 2/4/8 모두 **폭발 0**, 정지 RMS **≤ 0.00045 m/s**(기준 0.01) |
| 부피 보존 | 팔꿈치 100° 이두 부피(바인드 대비) LBS 0.820 → **0.951**. 런타임 QA 포즈: 팔 꼬기 이두 0.793 → **0.951**, 깊은 스쿼트 복부 0.855 → **0.935** |
| 근육 활성화 | 이두는 팔꿈치 굽힘에서 자동(0→1), 섬유 수축이 부피를 유지한 채 모양을 **2.8 mm** 옮긴다(작다, 6절) |
| 표면 임베드 | 단일 사면체 무게중심 임베드는 격자 면을 따라 표면이 꺾였다(캡처 v1) → **Wendland C2 Shepard 16노드**로 교체해 꺾임 제거(4절) |
| GPU 적용 | 스키닝 직후 `cs_soft_embed` 1디스패치. GPU = CPU 기준 최대 4.77e-7 m. 1체 **0.006 ms**, 8체 0.044 ms |
| 런타임 | 기본 꺼짐. 1체 4부위 CPU **0.23~0.26 ms**, 강제로 8체 모두 켜면 2.1 ms(단일 스레드) → 가까운 주인공급만 켠다(URO 간격 1에서만 돔) |
| **NeDO Vulkan 포트(킬)** | 포트는 정확(CPU 기준 = torch 상대 3.5e-6, GPU = CPU 첫 스텝 6.0e-7 m). 그러나 0.5 ms 이하는 5반복(유휴 GPU **0.35~0.44 ms**)뿐이고 그때 관통 샘플 **34~38 > XPBD 24**. 관통이 XPBD와 같아지는 15반복은 최선 **1.95 ms**. 채택 조건 미달 → 킬, 재학습 판단 불필요(IMPOSSIBLE) |
| 가드레일 | 비트 동일 **12/12 장 0픽셀**(우프실론 3장면·경로 D D12·Skyline 42 두 장면, 각 2시점), perf_gate 경로 D 통과(p50 11.1/11.3 ms), 검증 오류 0, `/W4 /WX` 경고 0, **디버그 전체 시험 889/889 통과**(8절) |

## 2. 구현

| 축 | 파일 | 내용 |
| :--- | :--- | :--- |
| 부위·사면체화 | `engine/animation/{include/yunreal/animation/soft_tissue.hpp, src/soft_tissue_build.cpp}` | 프리셋 4부위(얼굴=head, 이두 좌우=upperarm→lowerarm, 복부=spine_01→spine_03). 몸 전체를 `rig_voxel`로 한 번 복셀화(해상도 160)하고, 타원체 안 셀을 Freudenthal(Kuhn) 셀당 6사면체로 나눈다. 셀 크기를 이분 탐색해 사면체 100~300개. TetGen 없이 자체 구현 |
| 앵커 | 같은 파일 | 노드 스킨 가중치 = 가까운 표면 정점 8개 역거리 평균의 상위 4본. 타원체 밖(q > 1.44)과 본 코어 캡슐 안 노드는 고정 |
| 임베드 | 같은 파일 | 표면 정점마다 반지름 1.75칸 안 격자 노드의 Wendland C2(ψ = (1−r/R)⁴(4r/R+1)) Shepard 가중치, 상위 16노드, × 타원체 감쇠(smoothstep q 0.55→1) |
| XPBD | `engine/animation/src/soft_tissue_solver.cpp` | small-steps(서브스텝당 1반복, 람다 초기화). 제약 순서: 목표 스프링(4 Hz) → 모서리(휴지 = 이번 프레임 스키닝 길이 × 섬유 수축, 12 Hz) → 부피(휴지 = 스키닝 부피 × 부위 단위 복원 배율, 강체) → 코어 캡슐 투영 → 스키닝에 대한 상대 속도 감쇠(9/s). 서브스텝 수 = round(4 × dt × 60). 잠재우기 20스텝, 폭발(비유한 값·오프셋 > 0.1 m) 시 스키닝으로 리셋 |
| GPU 임베드 | `engine/render/skin/src/character_skinning_soft.cpp`, `shaders/skin/soft_embed.slang` | 같은 `character_skinning` 패스 안, 이번 기록에서 스키닝된 인스턴스만. `cs_skin`은 그대로. 직전 위치 버퍼는 스키닝 커널이 이미 써 두어 변형 모션 벡터가 소프트 움직임을 포함 |
| ECS·런타임·MCP | `SkinnedCharacter::{soft_tissue, soft_activation, soft_substeps}`(끝에 추가, 빈 문자열 = 끔), `engine/runtime/src/runtime_character_soft.cpp`, MCP `character.drive {soft_tissue, soft_activation, soft_substeps, soft_bench}`·`character.status`(부위별 사면체·임베드 수·step ms·최대 오프셋·RMS·부피비·활성화·코어 접촉·뒤집힌 사면체·잠듦·폭발 수) | 부위는 처음 켤 때 지연 빌드(1체 4부위 약 110~160 ms, `load_ms`에 포함). URO 간격 1일 때만 돈다 |
| NeDO 포트(벤치 전용) | `engine/render/{include/yunreal/render/nedo_solver.hpp, skin/src/nedo_solver.cpp}`, `shaders/skin/nedo_solver.slang` | 5절 |
| 시험 | `tests/unit/anim_vfx/{test_soft_tissue.cpp, test_soft_tissue_nedo.cpp, soft_tissue_scenes.hpp, nedo_reference.hpp}` | `[soft][204]` 8건(가중치 없으면 NeDO 3건은 빈 통과) |

계획과 달라진 점:
- 부피 휴지를 사면체별 바인드 부피로 두면 idle 자세에서 이두가 5.8 cm 밀려났다(스키닝 모양과 바인드 모양의 사면체별 차이를 다 되돌리려 함). **사면체 휴지 = 스키닝 부피 × 부위 전체 복원 배율**(바인드 총부피 / 스키닝 총부피)로 바꿨다. 부위 부피는 복원하고 모양은 스키닝을 따른다.
- 활성화 곡선: 계획의 20°→120° 대신 **바인드 굽힘 각 + 10°부터 80°에 걸쳐 0→1**(안드로이드 바인드 팔꿈치 각이 이미 굽어 있어 바인드 기준으로 잰다).
- 임베드: 계획의 무게중심 좌표 → Shepard 16노드(4절 캡처가 근거).

## 3. XPBD 수치(릴리스, 시나리오 660프레임)

격자(부위마다 사면체 198개):

| 부위 | 셀 | 노드(자유) | 임베드 정점 | 코어 반지름 | 빌드 |
| :--- | ---: | ---: | ---: | ---: | ---: |
| face | 0.049 m | 82 (36) | 2874 | 0.037 m | 39~56 ms |
| biceps_l | 0.046 m | 84 (33) | 172 | 0.021 m | 39~42 ms |
| biceps_r | 0.046 m | 88 (33) | 172 | 0.021 m | 39~42 ms |
| belly | 0.061 m | 83 (29) | 74 | 0.095 m | 39~42 ms |

시나리오(걷기 4 s, 2 s 뒤 60°/s 회전 → 루트 3 Hz ±8 cm 좌우·6 Hz ±3 cm 상하 흔들기 2 s → 팔꿈치 0→110→0° 2 s → 정지 3 s), 4서브스텝:

| 부위 | 평균 µs | 걷기/흔들기/굽힘 최대 오프셋 | 정지 RMS | 부피비 범위 | 폭발 | 관통 샘플(LBS) | 뒤집힌 사면체(LBS) |
| :--- | ---: | :--- | ---: | :--- | ---: | ---: | ---: |
| face | 38~39 | 1.4 / 5.4 / 2.0 cm | 0.00011 | 0.991~1.004 | 0 | 0 (0) | 0 (0) |
| biceps_l | 45~55 | 1.4 / 2.8 / 2.2 cm | 0.00009 | 0.948~0.999 | 0 | 12 (12) | 3150 (2971) |
| biceps_r | 51 | 1.7 / 1.6 / 3.5 cm | 0.00007 | 0.934~0.983 | 0 | 12 (12) | 5013 (5103) |
| belly | 34~35 | 1.0 / 3.9 / 1.5 cm | 0.00011 | 0.987~0.997 | 0 | 0 (0) | 0 (0) |

- 서브스텝 2: 20~31 µs, 8: 61~87 µs. 모두 폭발 0, 정지 RMS ≤ 0.00045 m/s. 4를 기본으로 둔다(8은 정지 RMS가 약간 크고 비용 2배).
- 가끔 한 스텝이 0.3~0.7 ms로 튄다(같은 시험 반복마다 다른 부위, OS 스케줄링·다른 워커 빌드). 4부위 합 p50 0.25 ms, p99 0.33~0.36 ms(NeDO 비교 시험의 XPBD 행).
- 이두의 뒤집힌 사면체는 대부분 **LBS 목표 자체가 뒤집힌** 사면체다(팔꿈치 근처 셀이 굽힘에서 접힘). 모서리 휴지가 스키닝 길이라 XPBD가 이를 펴지 않는다. 관통 샘플(코어 캡슐 안 임베드 정점)은 LBS와 같다(악화 없음).
- 활성화(팔꿈치 100° 고정 180프레임): a=0 부피 0.951, a=1 0.949(LBS 0.820), 활성화로 움직인 최대 거리 2.8 mm.

## 4. 시각(전/후 캡처)

`tools/capture_shots.py`(1080p lit 48프레임, 소프트 켠 뒤 `sim.step` 90). 커밋 사본 `shots/`, 원본 사본 `C:\Users\yph20\AppData\Local\YunReal\phase_d1b_shots\`(승인 전 삭제 금지).

| 장면 | 끔 / 켬 / 비교 |
| :--- | :--- |
| 팔 꼬기(QA `qa_cross_twist`, 이두 부피 0.793 → 0.951) | `C:\Users\yph20\AppData\Local\YunReal\phase_d1b_shots\pose_cross_soft_off.jpg` / `...\pose_cross_soft_on.jpg` / `...\pose_cross_off_vs_on.jpg`, 2배 확대 `...\pose_cross_crop.jpg`, 차이 ×8 `...\pose_cross_diff_x8.jpg` |
| 임베드 수정 근거(위 LBS, 가운데 v1 무게중심, 아래 v2 Shepard) | `C:\Users\yph20\AppData\Local\YunReal\phase_d1b_shots\pose_cross_embed_lbs_v1_v2.jpg`, v1 확대 `...\pose_cross_crop_v1_barycentric.jpg` |
| 머리 위 꼬기(`qa_overhead_twist`) | `...\pose_overhead_soft_off.jpg` / `...\pose_overhead_soft_on.jpg` / `...\pose_overhead_off_vs_on.jpg`, `...\pose_overhead_crop.jpg`(v1 `...\pose_overhead_crop_v1_barycentric.jpg`), `...\pose_overhead_diff_x8.jpg` |
| 경사로 걷기 150스텝(같은 스텝의 두 세션) | `...\walk_ramp_soft_off.jpg` / `...\walk_ramp_soft_on.jpg` / `...\walk_ramp_off_vs_on.jpg`, `...\walk_ramp_crop.jpg`, `...\walk_ramp_diff_x8.jpg` |

- v1(정점마다 사면체 하나의 무게중심 좌표)은 C0 보간이라 이웃 사면체 변형이 다르면 팔 아래 윤곽이 셀 크기(약 4.6 cm) 꺾은선으로 보였다. v2는 같은 노드 오프셋을 1.75칸 반지름 C2 커널로 섞어 꺾임이 없고 부피 복원은 유지된다. 분할 1(가중치 합 = 감쇠)이라 균일 이동은 그대로 재현하고, 노드 무게중심 오차는 2~4 mm(셀 4.6~6.1 cm)다.
- 걷는 중 차이는 상체 1 cm 안팎으로 작다(차이 ×8 이미지에서 몸통·팔만 밝다). 2차 운동은 흔들기·급정지에서 크다(흔들기 최대 5.4 cm, 3절).

## 5. NeDO vs XPBD

포트: 업스트림 `zhojyu/nedo`(Apache-2.0, 커밋 `7fdfb8c`)의 `LearnedOptimizer(width 96, depth 1)` 추론(특징 9 → 인코더 9-96-96 SiLU → norm1 → 이웃 평균(자기 고리 포함) 투영 → norm2 → MLP 96-384-96 GELU → output norm → 방향 헤드 tanh, 풀링 평균 → 스케일 헤드 → log_scale)과 `solver.py` 반복(제안 = 후보 + exp(log_scale) × 방향, 고정 노드 = 목표, 히스토리 = (기울기, 갱신, log_scale), 스텝 간 유지). 공개 체크포인트 `checkpoints/2026-12-08.pt`(파라미터 113,574개)는 `tools/nedo_extract.py`로 작업 트리 밖에 풀었다. 에너지는 XPBD와 같은 목표를 쓴다: 관성(스키닝 상대 감쇠 9/s) + 안정 Neo-Hookean(E 6 kPa, ν 0.45, 휴지 = 스키닝 모양 × 섬유 수축, 부피 목표 = XPBD와 같은 복원 배율) + 목표 스프링(질량 × (2π·4 Hz)²) + 코어 캡슐 벌점(1e4 N/m). 반복당 디스패치 3개(`nedo_grad` 부위당 1그룹, `nedo_encode`·`nedo_block` 노드 8개당 1그룹), 4부위(노드 337, 사면체 792)를 한 배치로 푼다.

정확도:
- CPU 기준 구현(`tests/unit/anim_vfx/nedo_reference.hpp`) vs 업스트림 torch(`tools/nedo_torch_check.py`, 임의 그래프 48노드): 갱신 오차 1.0e-8(최대 2.9e-3, 상대 3.5e-6), log_scale 오차 4.8e-7.
- GPU vs CPU: 첫 스텝 6.0e-7 m. 이후 스텝 차이(최대 수 mm)는 **CPU 자신의 1 µm 섭동 민감도와 같다**(목표를 1 µm 옮기면 4프레임 뒤 최대 7 mm 차이). 학습된 옵티마이저가 부동소수 잡음을 키운다는 뜻이고, 포트 오류가 아니다. 시험은 이 포락선 안에 있는지 본다.

성능 개선 과정(15반복, GPU 공유 상태라 절대값은 흔들림):

| 단계 | 블록 커널 ms/프레임 | 전체 GPU p50 |
| :--- | ---: | ---: |
| 첫 포트(가중치 [out][in]) | 6.66 | 7.82 ms |
| 가중치 [in][out] 전치(합쳐 읽기) | 6.79 | 7.69 ms |
| `acc[NB]`를 상수 경계로 언롤(로컬 메모리 스필 제거) | **1.06** | **1.95 ms** |

같은 시나리오, XPBD와 같은 루프(최종 측정, `nedo_compare.json` `final_rerun`과 `clamp_transposed_unrolled`):

| 솔버 | GPU 또는 CPU ms p50 | 관통 샘플(LBS 24) | 뒤집힌 사면체(LBS 8074) | 폭발 | 정지 RMS | 최대 오프셋 |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| XPBD 4서브스텝(CPU, 4부위) | **0.25** | **24** | 8163 | 0 | 0.00011 | 0.054 m |
| NeDO 5반복 | **0.35~0.44**(유휴) ~ 0.82 | **34~38**(실행마다 다름) | 7995 | 0 | 0.00009 | 0.094 m |
| NeDO 10반복 | 1.13 ~ 1.77 | 25 | 8075 | 0 | 0.00003 | 0.073 m |
| NeDO 15반복 | 1.95 ~ 3.95 | 24 | 8071 | 0 | 0.00003 | 0.071 m |

- 업스트림 DAT(접촉)가 없는 설정에는 log_scale 상한이 없어, 1/60 s 스텝에서 **폭발 22~30회**(최대 오프셋 수십 km)가 났다. 업스트림이 DAT와 함께 쓰는 상한 log(0.5 × 0.85 × 0.02 m)을 넣어 0회가 됐다(첫 측정 `no_log_scale_clamp`).
- 업스트림 기본은 dt 1/300 s, 30반복이다. 1/60 s에 맞추면 스텝당 150반복이 되어 비용은 더 커진다. 여기서는 오히려 유리하게 1/60 s × 5~15반복으로 쟀다.
- 판정: **≤ 0.5 ms이면서 관통 ≤ XPBD**를 동시에 만족하는 설정이 없다 → **킬**. 재학습(자기 지도, 업스트림 기준 RTX 4090 48분 + 비상업 데이터 대체)은 채택 조건을 넘은 뒤에만 따지기로 했으므로 하지 않는다.

## 6. 런타임 비용(1080p, `soft_bench.py`)

`soft_bench`는 매 프레임 dt 1/60로 솔버를 돌리고 잠재우기를 끈다(MCP 프로파일은 dt 0이라 그냥 두면 스킨만 따른다). 최악 비용이다.

| 장면 | LOD | 소프트 CPU ms | 임베드 GPU ms | 스킨 GPU ms | 부위 수 | 폭발 | 검증 오류 |
| :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1체 | auto | 0(URO: 원거리라 돌지 않음) | 0 | — | 4 | 0 | 0 |
| 1체 | full | **0.234** | **0.0058** | 0.0092 | 4 | 0 | 0 |
| 8체 | auto | 0 | 0 | 0.015 | 32 | 0 | 0 |
| 8체 | full | 2.107 | 0.044 | 0.058 | 32 | 0 | 0 |

- 프레임 p50 차이(Δp50)는 다른 워커의 GPU 부하로 같은 설정끼리도 2.8 ↔ 7.4 ms를 오가서 판정에 쓸 수 없다(json에 그대로 있음). 구성 요소 합: 1체 CPU 0.234 + GPU 0.015 ms.
- 8체 모두 켜면 CPU 2.1 ms(메인 스레드 직렬). 주인공·근거리 캐릭터 1~2체 전용으로 둔다(병렬화는 IMPOSSIBLE 남은 일).

## 7. 가드레일

- **기능 꺼짐 = 비트 동일**(`tools/bit_identity.py`, 기준 `9da5166` 릴리스 vs 새 릴리스, 1080p lit 48프레임): 경로 D D12 player·review_cam, 우프실론 core·v2·v3 각 2시점, **Skyline 42 d1a(캐릭터 2 + 걷기, 소프트 끔) Camera·ViewRamp, QA 포즈 장면 ViewCross·ViewArms** — **12/12 장 0픽셀**, 새 실행 재실행끼리도 12/12 0픽셀.
- **perf_gate**(`scripts/perf_budgets/pathd_ms1.json --runs 3 --only pathd_d12_player,pathd_d12_review_cam`, 예열 600, 300프레임, 검증 레이어 켬): 새 1회차 review_cam이 다른 워커 GPU 부하 회차(p50 25 ms, 기준도 같은 시각 한 회차 26.6 ms)로 p99 29.7 ms 실패 → 다시 재서 **새 2회차 두 항목 통과**(player p50 11.14 / p99 15.12 ms, review_cam 11.32 / 15.73 ms). 기준: 11.37 / 13.64, 11.26 / 17.64 ms. 정상 상태 새 파이프라인 0, 검증 오류 0. 경로 D 측정 에셋은 작업 트리 밖 사본을 정션으로 연결했다가 측정 뒤 지웠다.
- 1080p p50 ≤ 15.0 ms: 경로 D 11.1~11.4 ms(새·기준 같음, 이 날 GPU 클럭 기준), Skyline 42 벤치 장면 2.8~8.6 ms.
- 검증 오류 0: 모든 벤치·캡처·perf_gate 세션.
- 디버그 전체 시험(`scripts/build.ps1 -Preset windows-msvc-debug -Test`): 결과는 아래 8절.

## 8. 디버그 전체 시험

`scripts/build.ps1 -Preset windows-msvc-debug -Test`(새로 구성·전체 빌드, `/W4 /WX` 경고 0): **889/889 통과**.
- 첫 실행은 도구의 2시간 제한으로 843번째에서 멈췄다. 그때까지 804 통과, 39 실패였고 실패는 모두 스크립트(QuickJS·esbuild) 시험이었다. 이 작업 트리에 `sdk/ts/node_modules`가 없어 `find_sdk_ts_dir()`가 빈 경로를 돌려준 환경 문제다(`npm ci`로 설치 뒤 끝나고 지움).
- 설치 뒤 실패 39건 + 남은 844~889번 46건을 `ctest -I`로 다시 돌려 **85/85 통과**. 이 과정에서 `SkinnedCharacter` 새 필드가 `sdk/ts/yunreal.d.ts`에 빠져 있던 것을 찾아 고쳤다(생성기와 바이트 동일 시험 `D1: generated SDK d.ts ...`).
- 지형 G-Buffer 2.0 ms 기존 실패는 이번 실행에서는 통과했다.

## 9. OpenRigLogic 검토 메모(오너 결정 (a), 코드 없음)

- 라이선스: 상위 계획 조사대로 코드는 MIT, **샘플 DNA는 Fab 라이선스라 쓸 수 없다**. 쓰려면 자체 DNA(관절·블렌드셰이프·제어 매핑 정의)를 우리 메시에 맞춰 저작해야 한다.
- 비용: 이번 안드로이드는 MPFB2 몸 메시에 얼굴 블렌드셰이프·표정 관절이 없다. 리그 로직을 붙이려면 먼저 표정 셰이프 세트(조형 데이터)가 있어야 하고, 이는 D1-a에서도 막혔던 조형 데이터 문제와 같다.
- 역할 분담: 조음·표정(의도한 변형) = 리그 로직, 2차 운동·부피 보존(물리) = 이번 XPBD. 둘은 겹치지 않는다. 얼굴 XPBD 부위는 리그 로직 출력(스키닝 + 셰이프) 위에 그대로 얹을 수 있다(휴지 모양 = 이번 프레임 변형 모양이라).
- 결론: 표정 데이터가 생기기 전에는 도입 이득이 없다. 데이터가 생기면 런타임 평가기만 MIT 코드로 쓰는 방향을 다시 본다.

## 10. main rebase(항목 207 반영)

- 병합 직전 main에 항목 207(D1-a 교차검토: 캐릭터 입력 상한, 캐릭터별 건너뛰기)이 들어와 다시 rebase했다. 충돌은 MCP `character.status`·`character.drive` 설명과 스키마(207의 `maxItems` 1024 상한과 204의 `soft_*` 속성을 함께 둠), `runtime_character_state.hpp` include, 그리고 `character_skinning.cpp`였다. 마지막 것은 이번 작업에서 `character_skinning_internal.hpp`로 옮긴 `EpochRing` 주석에 207 설명을 옮겨 해결했다.
- 207 규칙에 맞춰 소프트 조직 GPU 업로드가 실패하면 프레임 전체가 아니라 그 캐릭터만 건너뛴다(`cr.skip`, `character.status` `skipped`).
- 재검증: 릴리스 전체 빌드 경고 0, 관련 시험 102/102 통과(207의 `character.drive` 상한 시험 포함), 스모크(Skyline 포즈 6체, 소프트 `all`): `soft_ms` 0.056, `skipped` 0, 검증 오류 0.
