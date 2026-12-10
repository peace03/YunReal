# 실험 보고서: FormFrame 기법 로드맵 P2 — GPU 스키닝 연결 · 클립 임포트/편집 API · 모션 QA

## 1. 범위와 클린룸 원칙
- 목표: (1) glTF 스킨 → ozz 스켈레톤 → Vulkan GPU 스키닝 렌더 연결, (2) glTF 애니메이션 클립 임포트와 최소 편집 연산 + MCP 도구, (3) ozz 샘플링 결과를 입력받는 순수 함수형 모션 QA 분석기 + MCP 도구(`anim.qa`).
- 클린룸: 외부 AGPL-3.0 저장소의 소스·JSON 스키마·파일은 열람·복사·이식·링크하지 않았습니다. 참고한 것은 이 저장소의 P0·P1 보고서에 적힌 기법 개념뿐입니다. 구현은 표준 알고리즘(선형 블렌드 스키닝, 쿼터니언 로그 기반 수치 미분, 3차 유한 차분 저크, 앤드루 단조 체인 볼록 껍질, 다각형 바깥 거리, 이항 [1 2 1]/4 필터, 3차 Hermite 보간, smoothstep 블렌드, 2-본 IK(샘플 생성기))만으로 YunReal 타입(`JointDesc`, `ClipDesc`, `yr::Result`)에 맞춰 새로 설계했습니다. 외부 라이브러리 추가는 없습니다(fastgltf·ozz·Slang은 기존 의존성).
- 자동 리깅은 범위 밖입니다.

## 2. 성공 기준 (구현 전에 확정)
| 항목 | 기준 |
|---|---|
| 1. GPU 스키닝 | (a) 스킨 샘플(`samples/anim/walker.gltf`)이 컴퓨트 LBS로 스키닝되어 래스터 렌더된다. (b) 같은 팔레트의 CPU 기준 LBS와 정점 위치 최대 오차 **< 1e-4 m**(30프레임 × 전 정점). (c) Vulkan 검증 오류 **0**. (d) 스틸 PNG·GIF 증거. |
| 2. 클립 임포트·편집 | (a) glTF 스킨·IBM·애니메이션(LINEAR/STEP/CUBICSPLINE 값) 임포트 시험 통과. (b) 편집 연산 4종(`smooth`, `rotate_delta`, `translate_delta`, `retime`) 단위 시험 통과(정량 검증 + 잘못된 입력 거부). (c) MCP `anim.import`·`anim.edit` 시험 통과. |
| 3. 모션 QA | (a) 합성 결함 클립 — 팝핑 주입 6종, 발 미끄러짐 주입 3종 — **100% 탐지**. (b) 정상 보행·대기 클립 **거짓 양성 0**. (c) 제안 패치(2의 편집 연산 형식)를 적용하면 재검사 **통과**(코어·MCP 양쪽). (d) 의도된 타격 프레임(`impacts`) 면제. (e) 게이트 응답 ≤ **1,800 B**, `batch.run`에서 사용 가능. |
| 공통 | 기존 시험 회귀 없음, 1st-party 경고 0(`/W4 /WX`). 시간 예산 시험 #493·#571은 이 PC 환경성 실패(P1 보고서)라 main과 비교만 한다. |

기준을 못 맞춘 항목은 킬하고 이유를 기록합니다.

## 3. 결과 요약
| 항목 | 판정 | 핵심 수치 |
|---|---|---|
| 1. GPU 스키닝 | **성공** | CPU 기준 대비 최대 정점 오차 **2.67e-7 m**(30프레임 × 1,891정점, 기준 1e-4 m), Vulkan 검증 메시지 **0건**, 프레임당 스키닝 디스패치+제출 평균 1.7–2.3 ms(Debug, 다른 워커 동시 빌드 중), PNG·GIF 증거 |
| 2. 클립 임포트·편집 | **성공** | 임포트 시험 통과, 편집 연산 5종(기준 4종 + `bridge`) 단위 시험 통과, MCP `anim.import`·`anim.edit` 시험 통과 |
| 3. 모션 QA | **성공** | 팝핑 주입 **6/6**, 발 미끄러짐 주입 **3/3** 탐지(100%), 정상 보행·대기 거짓 양성 **0**, 제안 패치 적용 후 재검사 **9/9 통과**(코어), MCP 게이트 패치 재검사 통과(팝핑·미끄러짐), 타격 면제·게이트 ≤1,800 B·`batch.run` 통과 |

킬한 항목은 없습니다. 단, 아래 §6의 한계(독립 렌더러, 합성 보행에 맞춘 임계값)는 후속 단계 과제입니다.

## 4. 구현
### 4.1 GPU 스키닝 (항목 1)
- `yr_animation`: `load_gltf_rig()`(`engine/animation/include/yunreal/animation/gltf_rig.hpp`)가 fastgltf로 스킨·역바인드 행렬·스킨드 메시(POSITION/NORMAL/JOINTS_0/WEIGHTS_0)·애니메이션을 읽어 `GltfSkinDesc`/`ClipDesc`/`SkinnedMeshData`로 만듭니다. 조인트가 아닌 조상 노드 변환은 루트 조인트에 접어 넣고, STEP은 중복 키, CUBICSPLINE은 값 요소만 사용합니다(무시한 채널 수는 `ignored_channels`). 가중치는 정규화하고 법선이 없으면 생성합니다.
- `AnimationSystem::sample_pose()`가 ozz `SamplingJob`+`LocalToModelJob` 결과(로컬 TRS·모델 행렬)를 돌려줍니다. 팔레트 = 모델 행렬 × 역바인드 행렬.
- 새 라이브러리 `yr_render_skin`(L2, `engine/render/skin/`)의 `SkinnedMeshRenderer`: 레스트 정점 SRV + 팔레트 구조화 버퍼 → 컴퓨트 셰이더 `cs_skin`(`shaders/skin/skinning.slang`, 64스레드, 4본 LBS) → 스키닝 정점 UAV → `vs_draw`가 `SV_VertexID`로 읽어 램버트 셰이딩 래스터. 바닥 체커 평면 포함. `read_skinned_positions()`로 GPU 결과를 읽어 CPU `skin_vertices_lbs()`와 비교합니다.
- 샘플 `samples/anim/walker.gltf`: 결정적 생성기 `docs/experiments/exp_ff_p2_motion/make_walker.py`(19조인트, 1,891정점, 보행 2 s·대기 2 s, 30 fps, 2-본 IK로 접지 발 고정).
- 증거: `walker_gpu_skinning.png`(스틸), `walker_gpu_skinning.gif`(보행 루프) — 이 폴더.

### 4.2 클립 임포트·편집 (항목 2)
- `apply_clip_edit(s)`(`engine/animation/include/yunreal/animation/clip_edit.hpp`): 연산 `smooth`(창 재샘플 + [1 2 1]/4 필터 `passes`회), `bridge`(창 안쪽을 양 끝 값·바깥 한 프레임 기울기의 3차 Hermite로 교체), `rotate_delta`(부모 공간 축·각도), `translate_delta`(부모 공간 오프셋), `retime`(구간 속도). 블렌드 `bump`/`ramp_hold`/`step`. 편집 창만 `fps` 격자로 조밀화하므로 창 밖 곡선은 그대로이고, 일괄 적용은 원자적(하나라도 잘못되면 전체 거부)입니다.
- `bridge`는 계획에 없던 5번째 연산입니다. 2프레임 스파이크 팝을 `smooth`로 고치면 가우시안이 스파이크 면적을 보존해 넓게 퍼뜨리고(허벅지 약 12° 잔여 혹), 빠른 유각기 곡선의 정점까지 깎아 발끝이 지면에 끌리는 새 결함(미끄러짐 0.30 m)을 만들었기 때문입니다. `bridge`는 원래 곡선을 거의 그대로 잇습니다(허벅지 원래 21.1/35.1/46.5° → 19.6/32.6/44.3°).
- MCP(`engine/ai_bridge/src/mcp_anim_tools.cpp`): `anim.import`(glTF → `*.yrclip.json`, 형식 `yunreal.anim_clip.v1`, 클립당 1파일), `anim.edit`(연산 최대 64개, `out_path`·`overwrite`), `anim.qa`(아래). `tools.domain`에 `anim` 도메인(도구 3개) 추가.

### 4.3 모션 QA (항목 3)
- 입력은 ozz 샘플(`sample_motion()` → `MotionSamples`: 프레임별 로컬 회전·모델 위치/회전), 분석은 순수 함수 `analyze_motion(samples, options)`입니다.
- 팝핑: 로컬 회전의 쿼터니언 로그 각속도 → 각가속도, 접지 전환 가드(±0.05 s) 밖에서 한계(기본 250 rad/s²) 초과 구간. 저크: 모델 위치 3차 차분(한계 2,500 m/s³), 조상 팝으로 설명되는 구간은 중복 보고하지 않음.
- 접지: 지점(발목·발끝) 높이 ≤ 지점별 최저 + 0.03 m(지면 +0.15 m 위에만 있는 지점은 접지 아님). 발 미끄러짐: 접지 중 수평 속도·누적 경로(0.2 m/s, 0.03 m). COM 이탈: 본 길이 가중 선분 중점 COM의 수평 투영이 접지점 볼록 껍질(발 반폭 ±0.05 m 확장)에서 0.08 m 넘게 0.1 s 이상 벗어난 구간.
- 면제: `impacts[{time_sec, radius_sec, label}]`와 겹치는 구간은 `exempt`(`impact:<label>`), 실패에서 제외.
- 제안 패치(편집 연산 형식 그대로):
  - 팝핑 → `bridge`. 분석기가 같은 `bridge_sequence()`를 샘플 회전에 재연하여 각가속도가 한계의 90% 아래가 되는 가장 짧은 창을 고릅니다(접지 국면 안에서만 확장). 실패 시 `smooth` 대체(가우시안 폭을 초과 비율에서 계산).
  - 저크 → 전 조인트 `smooth`. 미끄러짐 → 루트 `translate_delta`(`ramp_hold`)로 접지 발 이동 상쇄. COM 이탈 → 균형 조인트 `rotate_delta`(`bump`).
  - 모든 패치 창은 접지 국면 경계(착지·이륙)를 넘지 않게 자릅니다. 넘으면 고정된 발을 움직여 팝을 미끄러짐·균형 오류로 바꾸는 것이 실측으로 확인되었습니다(shin_l 팝 패치 후 COM 이탈 0.14 m·미끄러짐 0.08 m 잔존 → 자른 뒤 0).
- `anim.qa` 응답: `output_mode` `full`(스팬·발 통계·제안 편집) / `gate`(P0 규약: `passed`·`failures[code, metric, value, limit, target, fix]`·`omitted_count`·`suggested_patches[{op:"add", path:"/edits/-", value:<편집 연산>}]`, 1,800 B 상한). 같은 요청에 `edits` 배열을 주면 메모리에서 적용 후 검사하므로 패치를 그대로 붙여 재검사할 수 있고, 같은 값이 `anim.edit`의 `ops`로도 유효합니다. `batch.run`에서 `anim.import → anim.qa(gate) → anim.edit(only_if_pass)` 흐름 시험 통과.

## 5. 측정
### 5.1 GPU 스키닝
| 지표 | 값 | 기준 |
|---|---|---|
| 최대 \|GPU − CPU\| 정점 오차 | 2.66567e-07 m | < 1e-4 m |
| 비교 범위 | 30프레임 × 1,891정점 | — |
| Vulkan 검증 메시지(스키닝 시험) | 0건 | 0 |
| 스키닝 디스패치+제출 평균 | 1.75 ms(최근) / 2.26 ms(이전 실행), Debug | 참고치 |

### 5.2 모션 QA
| 클립 | 결과 |
|---|---|
| 정상 보행(2 s) | 통과, 스팬 0. 최대 각가속도 123.5 rad/s²(한계 250), 최대 저크 819 m/s³(2,500), 미끄러짐 0 m, 최대 COM 이탈 0.111 m(지속 0.1 s 미만이라 스팬 없음) |
| 정상 대기(2 s) | 통과, 스팬 0. 각가속도 2.39, 저크 29.3, 이탈 0 |
| 팝핑 주입 6종(30° 2프레임 스텝: shin_l@24, thigh_r@39, upperarm_l@9, spine@54, forearm_r@8, head@40) | 6/6 탐지, 제안 `bridge` 적용 후 6/6 재검사 통과 |
| 미끄러짐 주입 3종 | 3/3 탐지, 루트 패치 후 3/3 통과 |
| COM 이탈 주입(대기에 몸통 0.6 m 이동) | 탐지, 균형 패치 후 통과 |
| 타격 면제(forearm_r@40, `impacts` 반경 0.1 s) | 통과, `exempt_count ≥ 1`, 제안 편집 0 |
| MCP 게이트 | 정상 클립 게이트 < 150 B, 팝 16개 주입 시 ≤ 1,800 B(`omitted_count`로 잘림 보고) |

### 5.3 시험·빌드
- 빌드: `scripts/build.ps1 -Preset windows-msvc-debug -Test`, 전체 272단계 빌드 성공. 경고 11건은 모두 서드파티(`cpm-cache/quickjs`)이며 **1st-party 경고 0**.
- P2 시험: `yr_anim_vfx_tests "[animation][p2]"` 9개 케이스·489 단언 전부 통과, `yr_ai_bridge_tests "[anim]"` 4개 케이스·79 단언 전부 통과. 스키닝 시험 실행의 Vulkan 검증 메시지 0건.
- 전체 ctest(672개, 이 HEAD): 2시간 실행 제한 때문에 구간으로 나눠 실행했습니다.
  - 1–508: 1차 실행에서 #39와 스크립트 시험 28개가 실패했습니다. 스크립트 시험은 이 워크트리에 `sdk/ts/node_modules`가 없어(`find_sdk_ts_dir()`가 빈 경로 반환) 생긴 환경 문제이므로 `npm ci`(gitignore 대상) 후 428–508을 재실행해 **81/81 통과**. #39(RHI 텍스처·멀티프레임 GC)는 다른 워커 빌드와 GPU를 공유하던 1차 실행에서 83.6 s 후 `0xc0000409`, 재실행 1회에서 25 s 후 실패했고, 이후 단독 7회는 **7/7 통과**(3–4 s). 이번 변경은 `yr_rhi`를 수정하지 않았습니다.
  - 509–672: **162/164 통과**. 실패 2개는 시간 예산 시험 #542(지형 G-Buffer 1080p 예산, P1 번호 #493)와 #579(스트리밍 셀 로드 커밋 < 3 ms, P1 번호 #571)입니다. 새 시험이 추가돼 번호가 밀렸습니다.
- main 비교(같은 시간대, main과 같은 40cec49인 P1 워크트리의 Debug 빌드): 위 3개 시험을 두 빌드에서 2회씩 번갈아 실행했습니다.

| 시험 | P2 빌드 | main 빌드 |
|---|---|---|
| RHI 멀티프레임 GC(#39 / main #40) | 통과 2/2 (+ 단독 5/5) | 통과 2/2 |
| 지형 G-Buffer 1080p 예산(#542 / main #509) | 1/2 통과 | 1/2 통과 |
| 스트리밍 셀 로드 커밋(#579 / main #594) | 1/2 통과 | 2/2 통과 |

  시간 예산 두 시험은 두 빌드 모두 실행마다 결과가 바뀌며, P2는 지형 렌더·스트리밍 코드를 수정하지 않았으므로 P1 보고서와 같은 환경성 실패로 판단합니다. 회귀는 발견되지 않았습니다.

## 6. 남은 위험
- `SkinnedMeshRenderer`는 독립 렌더러(전용 바닥·램버트)로, 메인 PBR 렌더러·ECS 렌더 경로에는 아직 연결되지 않았습니다. 다음 단계에서 `yr_render` 프레임 그래프에 스킨드 드로우 패스로 통합해야 합니다.
- 임계값(각가속도 250 rad/s², 저크 2,500 m/s³, 접지 높이 0.03 m, 지지 여유 0.08 m)은 합성 보행 한 종으로 맞춘 값입니다. 모캡·키프레임 클립(달리기·점프 등)에서는 재보정이 필요하고, 정상 보행의 COM 이탈이 0.111 m로 여유(0.08 m)를 넘었다가 지속 시간 조건으로만 걸러진 점은 주의가 필요합니다.
- 패치는 휴리스틱입니다: 미끄러짐 패치는 루트를 움직이므로 다른 발이 동시에 접지 중이면 그 발이 밀릴 수 있고(합성 시험에서는 재검사로 확인), COM 패치는 자동 선택한 균형 조인트 회전 하나로 기울입니다.
- 제자리(in-place) 클립 전제: 루트 이동이 큰 클립에서의 미끄러짐 판정은 검증하지 않았습니다.
- 공개 헤더 `animation_system.hpp`에 `JointPose`/`PoseSample`/`sample_pose()`를 추가했습니다(기존 API 변경 없음). 이 때문에 `animation_system.cpp`가 376줄 → 431줄로 파일 크기 목표(400줄)를 넘었습니다. 내부 `SkeletonData`가 익명 네임스페이스에 있어 분리하려면 내부 헤더 도입이 필요하므로 후속 정리 과제로 남깁니다.

## 7. 교차검토 반영 (HEAD 6ecfecf 지적 2건)
1. **스키닝 가중치 검증** — 규칙: 네 가중치가 모두 유한하고 0 이상이며 합이 `1e-6`보다 커야 하고, 통과한 가중치는 합으로 나눠 정규화합니다. NaN/Inf, 음수, 전부 0인 가중치는 정점 번호와 함께 거부합니다. `render::normalize_skin_weights()`(`skinned_mesh_renderer.hpp`)로 공개했고, `SkinnedMeshRenderer::initialize()`가 업로드 전에 이 함수를 거친 가중치만 GPU에 올립니다. `load_gltf_rig()`도 같은 규칙으로 바꿨습니다(이전: 음수는 0으로 자르고 합 0이면 조인트 0에 1을 줌 → 이제 파일 거부). glTF 사양상 가중치는 음수가 아니고 합이 1이어야 하므로 깨진 입력은 조용히 고치지 않고 거부합니다. 시험: NaN, Inf, 음수, 합 0, 합 1e-8, 합 오버플로 거부, 합 4/0.2 정규화, 렌더러 `initialize` 거부 3종, ×3 가중치 메시를 항등 팔레트로 스키닝해 GPU 위치 = 레스트 위치(오차 < 1e-5 m)로 정규화가 GPU까지 반영되는지 확인.
2. **모션 샘플 크기 검증** — `kMaxMotionJoints = 1024`(스켈레톤 규칙과 같음), `kMaxMotionFrames = 144,001`(600 s × 240 fps, `sample_motion`의 기존 상한), `kMaxMotionJointFrames = 4,194,304`(샘플 메모리 상한)를 `motion_qa.hpp`에 두고, `analyze_motion` 검증이 곱셈 전에 두 인자를 먼저 상한과 비교합니다(곱이 넘칠 수 없음). `sample_motion`도 할당 전에 같은 상한을 확인합니다. `feet`·`impacts`·`ignore_joints`는 최대 256개.
   - MCP 경로 점검에서 같은 계열 문제를 하나 더 찾아 고쳤습니다. `anim.edit`/`anim.qa`의 `edits`에서 `retime`(speed 0.05)을 이어 쓰면 클립 길이가 매번 20배가 되고, 이어지는 `smooth`/`bridge`가 그 전체 창을 fps 격자로 조밀화해 메모리가 무한히 커질 수 있었습니다. `apply_clip_edit`에 입력·결과 클립 길이 ≤ 600 s, 스켈레톤 1..1024, 편집 전후 키 수 ≤ 4,194,304(조밀화 전에 `격자 키 × 채널 수`로 미리 계산)를 넣었습니다. `.yrclip.json` 입력은 기존 64 MiB·1,024관절 상한이 있고, `anim.qa`의 `fps`는 `sample_motion`이 [1, 240]으로 검사합니다.
   - 시험: 프레임 144,002 / 0xFFFFFFFF, 1,025관절(배열 크기는 일치) 거부, impacts 257개 거부, 1,024관절 × 600 s × 240 fps 샘플링 거부, 601 s 클립 편집 거부, retime 연쇄(2 → 40 → 800 s) 거부, 전 관절 600 s smooth 키 예산 거부(단일 관절은 허용), MCP `anim.edit`·`anim.qa` retime 연쇄와 impacts 257개 오류.
- 재검증: 전체 증분 빌드 성공, 1st-party 경고 0. `yr_anim_vfx_tests "[p2]"` 20개 케이스·624 단언 통과, `yr_ai_bridge_tests` 전체 43개 케이스·1,210 단언 통과, `yr_anim_vfx_tests` 전체 59개 케이스·2,634 단언 통과(2회 중 1회). 나머지 1회는 GPU 시험 12개가 Vulkan 장치 생성(`failed_create_debug_messenger`) 단계에서 실패했는데, main(40cec49) 빌드의 같은 바이너리도 2회 중 1회 같은 12개가 장치 생성에서 실패해 이 PC의 간헐적 환경 문제로 판단했습니다.

## 8. 재검토 반영 (HEAD d5d6795 지적 1건 + 참고 1건)
- **ozz 구성 전 상한 검사**: `sample_motion`이 관절 수(1..1024), fps로 계산한 프레임 수(≤ 144,001), 관절×프레임(≤ 4,194,304), 클립 키 수(`clip_key_count` ≤ `kMaxMotionClipKeys` = 4,194,304, 편집 상한과 같음)를 `build_skeleton`·`build_clip` 전에 모두 검사합니다. 상한을 넘는 입력은 ozz 데이터를 만들지 않고 거부합니다. 시험은 상한 초과 입력에 ozz가 따로 거부할 결함(NaN 키, 1,025관절)을 함께 넣고, 돌아온 오류가 ozz 메시지가 아닌 `size limits`인지 확인하는 방식으로 "ozz보다 먼저 거부"를 증명합니다(관절×프레임 초과 + NaN 키, 1,025관절, 키 4,194,305개 + NaN 키).
- **키 예산 정확화(참고 항목)**: `key_budget`이 편집 창이 교체할 기존 키(창 안의 해당 채널 키)를 빼고 격자 키를 더해 편집 후 키 수를 정확히 계산합니다. 시험: 14관절 × 2채널 × 240 fps × 600 s(4,032,028키) 클립에서 기존 관절 재스무딩은 키 수가 그대로라 허용, 새 관절은 거부.
- 함께 고친 것: 편집 창 격자 `grid()`가 `t += step` 누적(f32) 대신 프레임 번호로 시각을 계산합니다. 600 s 창에서는 누적 오차로 격자 간격·개수가 어긋날 수 있었습니다.
- 재검증: 전체 증분 빌드 성공, 1st-party 경고 0. `yr_anim_vfx_tests` 전체 59개 케이스·2,644 단언, `yr_ai_bridge_tests` 전체 43개 케이스·1,210 단언 통과(이번 실행에서는 Vulkan 장치 생성 실패 없음). 새 상한 시험 케이스는 Debug에서 3.7 s.

