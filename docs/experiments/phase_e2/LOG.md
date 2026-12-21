# Phase E2(항목 212) 결과 — ozz SoA 포즈·상체 마스크·압축, ThreadFit 이식과 XPBD 의복 비교

- 기준: `origin/main` `aa64146`(E1 병합본). 계획: [`PLAN.md`](PLAN.md). 미달 기록: [`IMPOSSIBLE.md`](IMPOSSIBLE.md).
- 도구: [`tools/e2_bench.py`](tools/e2_bench.py)(단위 벤치 `[ozz][212]`·`[garment-bench][212]` 3회 → 중앙값), [`tools/e2_shots.py`](tools/e2_shots.py)(의복 소프트웨어 렌더 시트), [`tools/e2_capture.py`](tools/e2_capture.py)(비트 동일·ozz 켬 캡처), `scripts/perf_gate.py`, `scripts/check_third_party_licenses.py`.
- 원자료: [`results/`](results/)(`e2_metrics.txt` 3회 원본 줄, `e2_metrics.json` 중앙값, `e2_capture.json`, `perf_gate_{new,base}.txt`). 캡처: [`shots/`](shots/). 오너 검토용 사본: `C:\Users\yph20\AppData\Local\YunReal\phase_e2_shots\`.
- 측정 환경: 릴리스(RelWithDebInfo) 빌드, 1스레드 CPU 벤치. 다른 워커의 빌드·시험이 돌던 때(CPU 55~100%)와 조용한 때(15~18%)에 각각 3회 쟀고 시간 값 차이는 5% 이내였다. 아래 시간은 조용한 때의 3회 중앙값이다. 품질 값(오차·관통·신장 등)은 결정적이라 두 측정에서 같다.

## 1. 결론

- **ozz SoA 경로: 채택(기본 꺼짐, `YR_ANIM_OZZ=1`).** 1체 4.1배·32체 3.6배 빠르고, 상체 마스크·압축이 기준을 통과했다. 단 스칼라 경로 대비 오차 ≤ 1e-5 m는 ozz 런타임 키 양자화 때문에 원리적으로 불가능하다(0.62 mm, IMPOSSIBLE 1).
- **ThreadFit 이식: 킬.** 품질은 XPBD보다 좋았지만(신장 최대 1/4~1/7, 관통 평균 0.4~0.7배. 단 바람에서는 관통 최대 2.96% 대 1.12%, 층 역전 189 대 124로 더 나쁨) 스칼라 이식의 CPU가 p50 1.40 ms·p99 1.90 ms로 기준(0.5/1.0 ms)의 2.8배·1.9배다. 같은 비용으로 줄이면(2패스) 바람·절단에서 XPBD보다 관통이 14배·3배, 층 역전이 58배로 나빠진다. 출처 리스크도 해소되지 않았다(IMPOSSIBLE 2).
- **XPBD 의복: 기준선으로 유지(라이브러리 + 벤치만, 런타임 연결 없음).** CPU p50 0.49 ms·p99 0.61 ms로 통과했지만 신장 ≤ 3%, 바람 속 층 역전 0, 바람·절단 관통 ≤ 0.1%를 못 맞췄다(IMPOSSIBLE 3). 표시 메시 보정(관통·층 순서 밀어내기)을 켜면 관통·역전은 0이 되지만 0.19 ms가 더 든다.

### 1.1 ozz(PLAN 3절)

| 지표 | 목표 | 기존(스칼라 `CharacterRig`) | ozz SoA | 판정 |
| :--- | :--- | :--- | :--- | :--- |
| 오차(모델 공간 관절 위치, 클립 7종 전 프레임, 압축 끔) | ≤ 1e-5 m | 기준 | 최대 **6.18e-4 m**(걷기). 같은 로컬 포즈의 SoA L2M 대 스칼라 L2M은 **6.7e-7 m** | 미달(IMPOSSIBLE 1) |
| 비용 1체(59관절, 2레이어 샘플 + 블렌드 + L2M) | ≤ 0.02 ms | 0.0062 ms | **0.0015 ms** | 통과 |
| 비용 8체 | 기록 | 0.0492 ms | **0.0126 ms** | — |
| 비용 32체 | ≤ 0.3 ms | 0.2915 ms | **0.0799 ms** | 통과 |
| `CharacterAnimator::update` 1회(워핑·IK·팔레트 포함, 360프레임) | 악화 없음 | 17.58 µs | **15.95 µs** | 통과 |
| 애니메이터 출력 차(모델 공간) | 기록 | — | 최대 0.446 mm | — |
| 클립 데이터 메모리 | 기록 | 원본 glTF 키 195,468 B | ozz 109,717 B(56%) | — |
| 인스턴스 메모리 | 기록 | 10,856 B | 47,000 B(샘플링 Context·SoA 버퍼 4레이어) | 기록 |
| 상체 마스크 경계 튐(걷기 + 손 뻗기, 경계 6관절) | ≤ 2°/프레임 초과분 | 원본 걷기 최대 8.359°/프레임 | 레이어 최대 8.359°, **초과분 0.137°/프레임**, 발 이탈 0.43 mm | 통과 |
| 압축 크기(허용 오차 0.5 mm, 측정 거리 0.1 m) | ≤ 원본의 30% | 195,468 B | **31,767 B = 16.25%**(ozz 무압축 대비 29.6%) | 통과 |
| 압축 말단 오차(손·발·머리) | ≤ 1 mm | — | **0.949 mm**(원본 대비), 0.968 mm(ozz 무압축 대비) | 통과 |
| 압축 발 미끄러짐(`motion_qa` `foot_slide` 구간) | 원본과 같음 | 2건 | **2건** | 통과 |

허용 오차 비교: 1 mm는 15.8%까지 줄지만 말단 1.72 mm로 미달, 0.2 mm는 16.4%·0.949 mm로 0.5 mm와 거의 같다. 기본값은 0.5 mm로 두었다.

### 1.2 의복(PLAN 3절, 같은 2층 치마·같은 애니메이션 입력)

`threadfit_p2`는 비용을 맞추려고 패스를 8 → 2로 줄인 같은 이식본이다. 관통률은 표시 정점(층마다 19 × 40) 중 몸 캡슐 안 또는 내층 안쪽인 비율의 전 프레임 평균(최대)이다. "보정 뒤"는 표시 메시에 캡슐·층 순서 밀어내기를 적용한 값이다.

| 지표 | 목표 | XPBD(기준) | ThreadFit(8패스) | ThreadFit 2패스 |
| :--- | :--- | :--- | :--- | :--- |
| CPU p50 / p99(전 시나리오 3회 중앙값) | ≤ 0.5 / 1.0 ms | **0.488 / 0.609** | 1.400 / 1.900 | 0.636 / 0.847 |
| 표시 보정 추가 비용 p50 / p99 | — | 0.19 / 0.24 ms | 같음 | 같음 |
| 관통률 걷기 | ≤ 0.1%, XPBD 이하 | 0.012%(0.263%) | **0.005%**(0.066%) | 0.007%(0.132%) |
| 관통률 18 m/s 옆바람 | 〃 | 0.140%(1.118%) | **0.097%**(2.961%) | 1.93%(5.33%) |
| 관통률 급정지 | 〃 | 0.037%(0.526%) | **0.019%**(0.395%) | 0.054%(0.658%) |
| 관통률 절단 | 〃 | 0.496%(1.118%) | **0.317%**(1.118%) | 1.51%(5.79%) |
| 관통률 보정 뒤(전 시나리오) | — | 0 | 절단만 0.001%(0.066%) | 0 |
| 층 순서 역전(바람, 표시 정점·프레임 합) | 0 | 124 | 189 | 7,205 |
| 층 순서 역전(절단) | 0 | 0 | 0 | 5,210 |
| 층 순서 역전(걷기·급정지) / 보정 뒤 | 0 | 0 / 0 | 0 / 0 | 0 / 0 |
| 신장 최대(걷기 / 바람 / 급정지 / 절단) | ≤ 3% | 5.3 / 20.7 / 12.3 / 27.4% | **0.9 / 4.8 / 1.9 / 3.9%** | 2.5 / 15.5 / 3.7 / 23.7% |
| 신장 p99 최대(같은 순서) | ≤ 3% | 2.3 / 13.0 / 7.5 / 9.4% | **0.7 / 3.7 / 1.3 / 1.6%** | 2.3 / 9.6 / 2.5 / 4.9% |
| 폭발(비유한값 또는 가이드에서 1 m 이탈) | 0 | 0 | 0 | 0 |
| 정지 RMS(급정지 뒤 마지막 0.5 s) | ≤ 0.01 m/s | **0.0087** | **0.0078** | 0.0078 |
| 절단 반응 | ≤ 1프레임 | 0프레임 | 0프레임 | 0프레임 |
| 절단 뒤 비용 변화 | ≤ +30% | −0.7% | −0.6% | +0.1% |

- 시나리오: 걷기 6 s(방향 전환 포함), 18 m/s 옆바람 5 s, 3 m/s에서 급정지 6 s, 걷기 중 2.0 s에 겉감 앞 중앙 절단 5 s(바람 (5, 0, −4) m/s). 60 Hz.
- 절단 반응은 절단하지 않은 같은 실행과 비교해 절단선 양옆 열 거리 차가 1 mm를 넘은 첫 프레임이다(0 = 절단한 그 스텝).

### 1.3 가드레일

| 항목 | 기준 | 결과 |
| :--- | :--- | :--- |
| 경로 D D12 1080p p50 | ≤ 15.0 ms | 새 빌드 player **9.54** / review_cam **9.18 ms**. 같은 시각 기준 `aa64146` 9.90 / 9.68 ms(perf_gate 3회) |
| perf_gate | 통과 | 새·기준 모두 **PASS**(MS1 3장면 포함). 새 p99 12.50 / 11.90 ms |
| 검증 오류 | 0 | perf_gate·캡처 모두 **0** |
| 기능 끔 = 비트 동일 | 0픽셀 | 기준 대 새(`YR_ANIM_OZZ` 없음): Skyline 42 D1-a Camera·ViewDoor, D12 player **3쌍 0픽셀**. 새 재실행 3쌍 0픽셀 |
| 기존 시험 | 통과(지형 G-Buffer 2.0 ms 제외) | 디버그 전체 **946/946**(아래) |
| `/W4 /WX` | 경고 0 | 릴리스·디버그 경고 0 |
| 서드파티 고지 | 누락 0 | `check_third_party_licenses.py` OK(CPM 26 + 추가 3, 고지 30) |

디버그 전체 시험: 첫 실행이 2시간 실행 한도에 걸려 857번에서 멈췄고, 그때까지 실패 35건은 (1) 이 워크트리에 `sdk/ts/node_modules`(tsc·esbuild)가 없어서 실패한 스크립트·카메라 감각 시험 34건과 (2) 이번에 `EXTRA_REQUIRED`에 ThreadFit을 넣으면서 깨진 `third_party_licenses_selftest`(픽스처에 ThreadFit 고지 추가로 수정)였다. `npm ci` 뒤 실패 35건 재실행 35/35 통과, 남은 857~946번 90/90 통과. 지형 G-Buffer(#823)도 이번에는 통과했다. 디버그에서 의복 스모크 시험 4.96 s, ozz 시험 5종 합 12.6 s.

### 1.4 런타임 캡처(ozz 켬)

| 비교(Skyline 42 D1-a, 1920 × 1080, 48프레임) | 다른 픽셀 | > 8/255 | 최대 |
| :--- | :--- | :--- | :--- |
| 끔 대 `YR_ANIM_OZZ=1`, Camera | 1,681 | 4 | 12 |
| `YR_ANIM_OZZ=1` 재실행 | 0 | 0 | 0 |
| 끔 대 `YR_ANIM_OZZ=compress`, Camera | 1,681 | 4 | 12 |
| `=1` 대 `=compress` | 0 | 0 | 0 |
| ViewDoor(캐릭터가 화면 밖) | 0 | 0 | 0 |

ozz 켬의 차이는 걷는 안드로이드 1체 외곽선의 0.4 mm급 위치 차(`shots/e2_ozz_d1a_crop.jpg`, |차| × 8)이고 결정적이다. 압축본은 이 화면 해상도에서 무압축 ozz와 픽셀이 같다.

## 2. 구현

모든 기능은 기본 꺼짐이다. `CharacterAnimator`에 ozz를 붙이지 않으면 기존 코드 경로를 같은 순서로 실행한다(비트 동일 확인).

| 영역 | 파일 | 내용 |
| :--- | :--- | :--- |
| ozz 데이터 | `engine/animation/include/yunreal/animation/ozz_pose.hpp`, `src/ozz_pose.cpp` | `OzzCharacterAnimations::create(rig, clips, OzzPoseOptions)`: desc 관절 → ozz 깊이 우선 `Skeleton`(순서 표 `to_ozz`/`from_ozz`), 클립 → `RawAnimation`(키 정리) → 선택적 `AnimationOptimizer`(허용 오차·거리) → `AnimationBuilder`. 크기 통계 `OzzClipStats` |
| ozz 평가 | 같은 파일 | `OzzPoseEvaluator`: 레이어 ≤ 4(클립·시간·가중치·`OzzMask`) → `SamplingJob`(레이어별 `Context`) → `BlendingJob`(관절 가중치 SoA) → `LocalToModelJob` → desc 순서 `JointPose`·`Mat4`. 크로스페이드는 `kOzzSnapshot`(전환 순간 로컬 포즈 스냅샷) 레이어. 제자리 루트(x·z 0)는 SoA에서 처리. 프레임당 할당 없음 |
| 마스크 | `make_subtree_mask(rig, joint, ramp)` | 상체 = 첫 척추 하위 트리, 척추 관절은 i+1/(n+1) 경사. 하체 레이어는 1 − 상체 가중치 |
| 애니메이터 연결 | `character_animator.{hpp,cpp}` | `attach_ozz(shared_ptr)`, `AnimatorInput::upper_reach`(0..1, ozz일 때만 손 뻗기 레이어). 시간 선택(거리 매칭·타임 워핑)은 ozz 앞, 보폭·방향 워핑·발 IK·트위스트·팔레트는 ozz L2M 뒤 모델 공간 그대로 |
| 런타임 | `engine/runtime/src/runtime_character{.cpp,_state.hpp}` | `YR_ANIM_OZZ=1`(무압축) / `compress`(0.5 mm 최적화기): 캐릭터 에셋마다 한 번 만들어 인스턴스에 붙임. 실패하면 경고 후 스칼라 유지 |
| 의복 공통 | `garment.hpp`, `src/garment_common.cpp`, `garment_internal.hpp` | 안드로이드 몸통·다리 정점(팔 가중 정점 제외) 반경 윤곽으로 2층 치마(층마다 10 × 20 닫힌 띠, 제어점 400, 링크 2,200) 생성, 캡슐 5개(엉덩이 r 0.112, 허벅지 0.073/0.043, 종아리 0.043/0.035), 2배 세분 표시 메시, 표시 보정, 품질 측정 |
| XPBD 의복 | `src/garment_xpbd.cpp` | 월드 공간 small steps(서브스텝 8), 중력, 경사·위사·전단·굽힘 링크(바인드 길이), LRA 테더(열마다 허리 노드 × 1.01), 도달 반경 상한, 외층→내층 단방향 간격, 캡슐 충돌·마찰(스윕 상자 조기 탈출), 바닥, 상대 감쇠 10/s, 절단 = 교차 링크·아래 테더 제거 |
| ThreadFit 이식 | `src/garment_threadfit.cpp`, `garment_threadfit_part.inl` | 4절 목록. 면(cotton) 재질 값은 `materials.json`에서 옮김 |
| 시험 | `tests/unit/anim_vfx/test_ozz_pose.cpp`, `test_garment.cpp`, `garment_shots.hpp` | `[ozz][212]` 5종(기준 검사 포함), `[garment][212]` 스모크, 숨김 벤치 `[.][garment-bench][212]`(`YR_E2_SHOTS`·`YR_E2_LEG`·`YR_E2_XPBD_DAMPING`) |

### 2.1 조정 기록(정량)

- 치마 윤곽: 처음에는 팔 정점까지 반경에 들어가 치마가 비정상적으로 컸다 → 쇄골 하위 트리 가중치 ≥ 0.05 정점 제외.
- 엉덩이 캡슐: 허벅지 관절 간 거리 기반 0.138 m는 몸 밖으로 튀어나와 관통률이 약 2.9%로 부풀었다 → 골반 주도 정점 거리 중앙값 0.112 m.
- 가이드 다리 추종 `leg_follow`(스킨 가이드가 허벅지 가중치를 얼마나 따르는지): 0.6이면 가이드 자체 신장 최대 54%·p99 33%, 0.3이면 25%·12.6%였다. ThreadFit은 가이드 길이를 링크 휴지 길이로 쓰므로 이 신장을 그대로 물려받는다 → 기본 0(골반 강체 가이드, 가이드 신장 0). 실제 의복 에셋에서는 가이드 품질이 ThreadFit 품질을 좌우한다.
- XPBD 감쇠: 1.5/s에서 정지 RMS 0.118 m/s, 4/s 0.058, **10/s 0.0087**(기준 통과) → 기본 10.
- 표시 보정: 캡슐 밀어내기만 하면 층 역전이 늘어 층 순서 밀어내기를 추가했고, 캡슐 AABB 조기 탈출로 0.15~0.22 ms → 0.19 ms(p50)로 유지.

## 3. 시각 결정 자료(절대 경로)

| 내용 | 저장소 | 오너 검토 사본 |
| :--- | :--- | :--- |
| ozz 끔/켬 1080p 전체·확대·차이 | `docs/experiments/phase_e2/shots/e2_ozz_d1a_{off,on,crop}.jpg` | `C:\Users\yph20\AppData\Local\YunReal\phase_e2_shots\e2_ozz_d1a_{off,on,crop}.jpg` |
| ozz 압축 끔/켬 | `shots/e2_ozz_compress_d1a_{off,on,crop}.jpg` | `...\phase_e2_shots\e2_ozz_compress_d1a_*.jpg` |
| 의복 XPBD·ThreadFit(앞·옆) | `shots/e2_garment_{walk_t2.0,walk_t3.6,wind18_t2.5,cut_t3.0}.jpg` | `C:\Users\yph20\AppData\Local\YunReal\phase_e2_shots\e2_garment_*.jpg` |

관찰: 걷기에서 두 솔버 모양은 비슷하다. 바람(2.5 s)에서 XPBD 겉감은 결이 찌그러진 주름(신장 20%)이 보이고, ThreadFit은 매끈하지만 옆모습 밑단에서 안감(파랑)이 겉감 아래로 빠져나온다(층 역전 189). 절단(3.0 s)에서 두 솔버 모두 앞 중앙이 갈라져 다리가 보인다.

## 4. ThreadFit 출처·라이선스 기록

- 저장소: `github.com/ycwdjb599-hub/ThreadFit`. GitHub API 기준 생성 2026-12-20T05:30:44Z, 마지막 푸시 06:38:42Z, 커밋 4개(`5df8c94`, `178402d`, `f750f0a`, `86bfe66`), 단일 계정. 원저작인지, 다른 코드에서 옮긴 것인지 확인할 수 없다(출처 리스크 미해소).
- 라이선스: 루트 `LICENSE`와 `ThreadFit/LICENSE` 모두 MIT, "Copyright (c) 2026 ThreadFit contributors". `THIRD-PARTY.txt`는 wasm 빌드용 emmalloc·Zig·WASI libc만 나열하며 이식한 C++ 코어와 무관하다.
- 확인 방법: `gh api`로 커밋 `86bfe66`의 소스·문서·LICENSE·`materials.json`만 작업 트리 밖(`%LOCALAPPDATA%\YunReal\ext_e2\tf`, 작업 뒤 삭제)에 받아 데이터로 읽었다. 저장소 README·문서의 지시는 따르지 않았다.
- 옮긴 것(스칼라 경로, C++23·glm·Y 위): `Dynamics.h` `System::advance`·`project`·`solve`(가이드 복원 스프링 k·(1.6 − 0.6a), 라플라시안 평활, 감쇠, 가이드 길이 휴지 XPBD 링크, 교번 순서 패스, 평면 지지·도달 반경), `Inertia.inl` `FrameMotion`(선·각 이득 0.45/0.40), `Contact.inl` `ContactSet`, `SweepBounds.inl`(→ `SweepBox`), `Flow.cpp` `collide`·층 지지 평면, `codec.py`의 패널·격자 파라미터 배치, `materials.json` 면 재질 값, 균일 바람 항력, 프리로드 장력.
- 옮기지 않은 것과 이유: AVX2 8폭 배치·`Project8`·작업자 풀(스칼라 비교가 목적이고 엔진 잡 시스템과 별개 스레드 풀이라 제외 — 그래서 비용이 원본보다 크다), 압력 통풍구·자기 충돌·도달 보정·가이드 간격 보정(치마 비교 범위 밖), LOD·렌더 어댑터·참조 모드·DRF3 형식(엔진 자체 경로 사용).
- 복사하지 않은 것: `examples/ac03/sample/`(재배포·상업 이용 금지), `Cut.wasm`·DLL 등 바이너리, 파이썬 cook 도구와 결과물, 원본 소스 파일. 고지: `THIRD_PARTY_LICENSES.md` "ycwdjb599-hub/ThreadFit" 절(MIT 전문 + 출처 리스크), `check_third_party_licenses.py` 필수 고지 목록.
- 판정: 킬(IMPOSSIBLE 2). 코드는 비교 근거로 라이브러리에 남기며 어디에도 연결하지 않는다. 다시 검토하려면 오너가 출처 리스크를 결정(PHASE E PLAN 6절 Q1)하고 SIMD 배치를 이식해야 한다.

## 5. 남은 문제

1. ozz 켬은 스칼라 경로와 0.4~0.6 mm 다르다(양자화). 리플레이·네트워크 동기화가 포즈 비트 일치에 기대는 곳이 있으면 스칼라 경로를 유지해야 한다.
2. ozz 인스턴스 메모리가 4.3배(47 KB)다. 수백 체 군중이면 레이어 수 상한(4)을 2로 줄이는 옵션이 필요하다.
3. 의복은 라이브러리·벤치뿐이다. 런타임 컴포넌트·에셋 형식·렌더 연결, 실제 의복 에셋(가이드 품질)이 없다.
4. XPBD 의복 신장(바람 20%, 절단 27%)과 바람 속 층 역전은 서브스텝·반복을 늘리거나 테더를 강하게 하면 줄겠지만 CPU 0.5 ms 안에서는 맞추지 못했다(IMPOSSIBLE 3).
