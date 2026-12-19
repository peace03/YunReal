# Phase B 묶음 1 (항목 179): JejuOlle 엔진 요청 9건 + 오너 피드백 2건

- 요청 원문: JejuOlle `docs/engine_requests/pending/2026-12-19_1030_engine_72bfba8_integration.md` (b4ea057). JejuOlle 저장소는 읽기만 했고, 검증은 임시 사본(`git archive`)에서 했다.
- 기준 엔진: `72bfba8`. 측정 장비: RTX 3070 Laptop. 같은 시간에 다른 작업자의 `yunreal_player`가 계속 돌고 있어서, 절대 프레임 시간은 기준 대비로만 본다.
- 도구: `tools/` (재현·소크·캡처 합성·그래프), 수치: `results/`, 스크린샷: `shots/`.

## 상태 요약

| ID | 상태 | 한 줄 결론 |
| :--- | :---: | :--- |
| ECR-R01 DeviceLost | **해결** | 원인: BLAS 축출이 프레임 기록 도중 `wait_idle()`을 불렀다. 그래서 완료 에포크가 기록 중에 앞당겨졌고, 아직 제출 전인 같은 프레임이 쓰던 업로드 아레나 페이지가 재사용되어 상수가 덮였다(GPU 행 → TDR). 수정 두 가지: RHI가 사용자 명령 리스트 기록 중에는 에포크 표본을 미루고, BLAS/TLAS는 기록 중 대기 없이 에포크 기반 지연 해제 큐로 넘긴다. 원 재현 명령 3/3 실패 → 통과, 8로드 시퀀스 ×2 40/40 통과 |
| 오너 1: 장시간 실행 시 꺼짐 | **부분**(재현 안 됨, 계측·추정 원인 기록) | 실게임 모드 소크: 수정 후 12분 + 15분(시간대 7바퀴), 수정 전 72bfba8 15분 모두 종료·오류 0. VRAM·RSS·핸들·RHI 객체 수가 평탄해서 누수는 없다. 추정 원인 ① R01(메시의 모든 인스턴스가 RT 장면에서 600틱 빠지면 발생 → `vk::DeviceLostError` → 메인 `catch` → 종료 코드 1, 창이 그냥 닫힘) ② 오디오 스레드 예외(잡히지 않으면 `std::terminate`, 로그 없이 종료). ①은 고쳤고, ②는 격리하고 로그를 남기게 했다. 다음 발생 때 증거가 남도록 `YR_RESOURCE_LOG_FRAMES`와 디바이스 폴트 보고를 추가했다 |
| 오너 2: proc:leaves 어색함 | **해결**(청감 확인은 오너) | 공명 핑과 4.5 kHz 흰 잡음 띠를 뺐다. 돌풍 밀도를 따르는 두 층 잎 접촉 알갱이(부드러운 1.5/22 ms, 바삭한 0.5/7 ms) + 옅은 공기층(0.45~3.2 kHz)으로 바꿨다. 스펙트럼 무게중심 7.5~8.6 kHz → 4.5~4.6 kHz |
| ECR-G15 glTF 재질 키 | **해결** | `MeshRenderer.part_materials`(FoliageSpecies 와 같은 규칙). 창 판 엔티티 18개 없이 glTF `window_glow` 재질 이름 하나로 인테리어 매핑이 같은 그림으로 나온다. `basalt`에는 높이 블렌드 + POM 재질을 걸었다. 재질 경고·Vulkan 오류 0 |
| ECR-G14 프로브 GI 그늘 톤 | **해결**(톤 선택은 오너) | `probe_gi_ground_bounce`(지형 바운스 알베도 배율), `probe_gi_tint`, `probe_gi_ibl_mix`(IBL 환경광 혼합) 추가. 기본값이면 비트 동일 |
| ECR-G16 rock_detail 띠 | **해결** | 근본 원인: 층리 띠 톤(±15%)이 강도·가중치와 무관하게 100%로 곱해졌다. 그래서 0.4/0.6/1.0 모두 같은 등고선 띠로 보였다(요청 관찰과 일치). 이 버그를 고치고, 거리 페이드·면적 패치 옵션을 추가했다 |
| ECR-A01 음향이 mesh 콜라이더 무시 | **해결** | 정적 mesh/convex 콜라이더와 지형 높이장을 음향 BVH에 넣었다. 지면은 반사는 하되 둘러싸지 않는 것으로 처리한다(열린 지형에 가짜 잔향 없음). 메시·지형 차폐는 능선 회절로 처리한다. 콜라이더별 음향 재질도 추가 |
| ECR-A02 발걸음 경도 | **해결** | `TerrainLayer.footstep_hardness` → 스플랫 가중 평균(급경사면은 절벽 레이어)으로 `proc:footsteps`의 `hardness`를 구동 |
| ECR-A03 파도 소리 구동 | **해결**(버그 포함) | 실제 엔진은 "같은 엔티티"가 아니라 엔티티 순서상 **첫 번째 visible 수체**를 모든 파도 음원이 읽었다. 그래서 백록담 화구호(파고 0.02 m)가 해안 파도를 구동할 수 있었다. 이제는 자기 수체 → 30 m 안의 가장 가까운 유한 수체 → 첫 무한 바다 순으로 고른다 |
| ECR-G17 56° 폭포 | **부분** | 원인 1(확인): 시트를 지형 위 0.35 m에 두고 `foam_depth_m 0.4`를 주면 접촉 포말 띠가 시트 전체를 덮는다. `foam_depth_m ≤ 띄운 높이/3`이면 물줄기 결이 살아난다. 원인 2: 완만한 경사면을 덮는 한 장 시트 모델이라 여전히 크림색 막대로 읽힌다. 경사 캐스케이드용 가닥 모델은 킬(IMPOSSIBLE.md) |
| ECR-G18 데칼 얼룩색 | **해결** | `Decal.stain_color`·`stain_mix`: 절차 패턴 알베도를 밝은 백화나 녹물색으로 섞는다. 기본 0이면 비트 동일 |

## ECR-R01: 재현 · 로그 · 근본 원인

### 재현
1. 원 명령(JejuOlle): `node tools/capture_views.mjs --out out/r01_a --views default --only hut_front,hut_wall_close,choga,orchard,spawn --perf 200 --rounds 3 --frames 2 --perf-variants scene,off_interior --variants docs/experiments/engine_integration_2026/variants.json`. 결과 FAIL(`results/r01/r01_a_stdout.txt`).
2. 한 프로세스 반복 로드 탐침 `tools/r01_probe.mjs`(`JEJU_ROOT` 지정):
   - 4로드: 통과.
   - 8로드·6로드 ×2: 매번 1단계 `orchard`에서 약 520프레임 뒤 실패. 두 번 모두 "last submission 3788, completed epoch 1885"(`results/r01/r01_run3_*`).
3. 결정적 재현: 축출 간격을 30틱으로 줄인 임시 실험 빌드에서 2/2 실패(submission 1068, `r01_exp30_*_player.log`). 이 실험 코드는 제거했다.

### 로그
- 디바이스 폴트(VK_EXT_device_fault, 이번에 추가한 보고): 메모리 폴트 주소 없이 `ip_unknown` 명령어 포인터만 21개 남았다. 페이지 폴트가 아니라 셰이더가 잘못된 상수로 멈춘 TDR이라는 뜻이다. 가속 구조 주소와도 겹치지 않았다.
- 검증 레이어 오류 0(요청 보고와 같음). 기록 순서 위반이 아니라 CPU 쪽 수명 문제라서 레이어가 잡지 못한다.

### 근본 원인
- 창 판 엔티티 18개를 뺀 장면을 로드하면 그 메시의 BLAS가 쓰이지 않게 된다. `RtGiPipeline::build_acceleration_structures`는 600 빌드 틱 뒤 그 BLAS를 축출하면서 RDG `rt_accel_build` 콜백 안, 즉 **프레임 명령 리스트를 기록하는 도중에** `device.wait_idle()`을 불렀다.
- `wait_idle()`은 `sample_completed_epoch()`로 완료 에포크를 "모든 제출 완료"까지 올린다. 그런데 기록 중인 프레임은 아직 제출 전이고, 그 프레임이 이미 쓴 업로드 아레나(RtUploadArena, PBR RingBufferArena, postfx)의 페이지는 `page.epoch < completed`라서 재사용 가능으로 판정된다. 같은 프레임의 뒤쪽 패스가 그 페이지에 다시 써서 앞쪽 패스의 상수·인스턴스 데이터를 덮었다 → GPU 행 → TDR → `getSemaphoreCounterValue: ErrorDeviceLost`.
- 반복 로드 수·시점 수에 따라 "간헐적"이었던 이유: 축출은 BLAS가 600틱 동안 안 쓰여야 일어나므로, 측정 프레임 수가 그 문턱을 넘는 시퀀스에서만 터졌다.

### 수정(임시방편 아님: 두 결함 모두 제거)
1. RHI(`rhi_device_vk.cpp`): 사용자 명령 리스트가 기록 중인 동안(`begin()`~`end()`/소멸, 내부 업로드 리스트 제외)에는 `sample_completed_epoch()`가 에포크를 올리지 않는다. 기록 중의 `wait_idle`이나 중첩 동기 제출이 아레나 재사용을 일으킬 수 없다. 단위 테스트 `test_rhi_epoch.cpp`(`[epoch]`, 12개 단언)로 검증했다.
2. RT(`rt_gi_accel.cpp`): BLAS 축출과 TLAS 확장은 `wait_idle` + 즉시 파괴 대신 `retire_accel()`로 넘긴다(완료 에포크 + 9에서 해제, 파이프라인 파괴 때 일괄 해제). 기록 중 CPU-GPU 동기화가 사라진다.
3. 진단: VK_EXT_device_fault를 켜고, 디바이스 손실 때 폴트 주소와 가장 가까운 가속 구조(살아 있는 것과 최근 파괴된 것 512개)를 한 번 로그로 남긴다(`rhi_device_fault_vk.cpp`).

### 검증
- RHI 수정만 넣은 상태(축출 30틱 + `wait_idle` 유지): 2/2 통과(`r01_fix30_*`).
- 전체 수정: 원 명령 통과(검증 레이어 로드, `vulkan_errors 0`, `material_warnings 0`, scene p50 9.26 / p95 15.38 ms, off_interior p50 8.65 ms, `r01_fixed_orig_*`). 8로드 시퀀스 ×2 각 40/40 시점 통과(`r01_fixed_*`).

## 오너 1: 장시간 실행 소크 테스트

- 스크립트: `tools/soak_game.mjs`(+ `soak_sampler.ps1`, `soak_inject.ps1`).
  - MCP가 아니라 **실게임 모드**(`--bg-input`)로 플레이어를 띄운다. 동시에 실행 중인 다른 플레이어와 섞이지 않도록 입력은 자식 PID 창에만 보낸다.
  - 한 바퀴(약 70초)는 순간이동 1~6 → 달리기·회전 → 시간대 넘김 `T`를 6번 하고, 끝에 드론 투어 `G`를 한 번 한다.
  - OS 지표는 10초마다 기록한다: 작업 집합, 전용 바이트, 핸들, 스레드, GPU 프로세스 전용 메모리(성능 카운터).
  - 엔진 지표는 `YR_RESOURCE_LOG_FRAMES=600`으로 600프레임마다 `[soak]` 로그를 남긴다: VK_EXT_memory_budget VRAM, 살아 있는 텍스처·버퍼·PSO·AS, 바인딩 셋 캐시.
- 결과(`results/soak/*/soak_summary.json`, `soak_os.csv`, `soak_engine.csv`, 그래프 `shots/soak_timeline.png`):

| 실행 | 주행 시간 | 종료·오류 | 작업 집합 MB(60 s 뒤 → 끝) | 전용 MB | GPU 전용 MB | 핸들 | 엔진 VRAM MB | 텍스처/버퍼/PSO/AS | 후반 기울기(분당) |
| :--- | ---: | :---: | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| 수정 후 12분 | 740 s | 없음 / 0 | 818 → 665 | 2347 → 2340 | 1664 → 1659 | 1102 → 1082 | 1648 → 1661 | 195/229/101/34 고정 | 작업 집합 −0.01, 전용 −0.05, 핸들 −2.0 |
| 수정 후 15분(시간대 75회 전환, 약 7바퀴) | 912 s | 없음 / 0 | 837 → 684 | 2365 → 2358 | 1671 → 1667 | 1102 → 1084 | 1648 → 1663 | 195/229/101/34 고정 | 작업 집합 −4.1, 전용 −0.9, 핸들 −0.7 |
| 수정 전 72bfba8 15분(같은 주행) | 914 s | 없음 / 0 | 771 → 649 | 2315 → 2276 | 1664 → 1661 | 1021 → 1005 | (계측 없음) | (계측 없음) | 작업 집합 −6.9, 전용 −0.4, 핸들 −0.1 |

- 결론:
  - 시간에 따라 쌓이는 자원(VRAM·RSS·핸들·디스크립터/바인딩 셋·RHI 객체)은 세 실행 모두 평탄하다. 바인딩 셋 캐시는 215~260 사이에서 오르내리며 축출이 동작한다.
  - 수정 전 빌드도 이 주행으로는 15분 동안 꺼지지 않았다. 즉 **스크립트 주행으로는 재현되지 않았다.**
  - 주행 중 가속 구조 수가 34로 고정이었다. 이 주행에서는 BLAS 축출 조건(메시의 모든 인스턴스가 RT 장면에서 600틱 빠짐)이 생기지 않았다는 뜻이다.
- 추정 원인(우선순위):
  1. **R01과 같은 기전.** 게임 중 어떤 메시의 인스턴스가 모두 사라지는 경우에 해당한다(예: 같은 메시 수집물을 다 수확·획득, 스크립트로 숨김·삭제, 메시 교체). 600틱 뒤 기록 중 `wait_idle` → 아레나 덮어쓰기 → DeviceLost가 난다. `vk::DeviceLostError`가 `submit`/`wait`에서 던져지면 플레이어 `main`의 `catch`가 "Unhandled exception"을 stderr에만 쓰고 종료 코드 1로 끝난다. 그래서 창이 그냥 닫혀 보인다. 이번 수정으로 이 경로가 없어졌다.
  2. **오디오 스레드 예외.** `audio_thread`에는 `try`가 없었다. 프레임 적용 중 예외(할당 실패, 컨테이너 범위 등)가 나면 `std::terminate`로 로그 없이 종료된다. 이제는 프레임 단위로 격리하고, `stats.async_errors`로 세며, 처음 8번은 `log_error`로 남긴다.
- 다음 발생 대비: 게임을 `YR_RESOURCE_LOG_FRAMES=600`으로 실행하고 로그를 보관하면, 꺼진 직전의 자원 추세와 `Vulkan device lost (...): device fault ...` 한 줄이 남는다.

## 오너 2: proc:leaves 재설계

- 이전 체인:
  - 4.5 kHz 대역의 흰 잡음에 pow3 펄럭임을 곱했다(빗자루가 쓰는 소리, 무게중심 약 8 kHz).
  - 거기에 공명 `Ping`(물방울 → "보글보글")을 더했다.
- 새 체인(`engine/audio/src/procedural_presets.cpp` `leaves_chain`):
  - 돌풍은 0.22 Hz + 0.75 Hz 매끈한 잡음으로 만든다. 활동도 = tanh(강도) × 돌풍.
  - 잎 접촉은 두 층의 푸아송 알갱이다. 부드러운 층은 1.5 ms 어택 / 22 ms 감쇠, 핑크 잡음 0.65~4.8 kHz. 바삭한 층은 0.5/7 ms, 흰 잡음 1.9~6.5 kHz. 밀도는 활동도 × `density`를 따르고, 크기는 무작위이며, 공명은 없다.
  - 그 아래에 옅은 공기층(핑크 0.45~3.2 kHz × 활동도^1.5)을 깐다.
  - 전체 레벨은 바람 세기와 돌풍을 따른다.
- 측정(`audio.preview_procedural`, 12 s, density 0.6):

| 강도 | 이전 RMS / 무게중심 | 이후 RMS / 무게중심 |
| :--- | :--- | :--- |
| 0.4 (calm) | 0.018 / 8.6 kHz | 0.0097 / 4.56 kHz |
| 1.0 (breeze) | 0.042 / 8.0 kHz | 0.0254 / 4.48 kHz |
| 2.0 (windy) | 0.060 / 7.5 kHz | 0.0397 / 4.61 kHz |

- 검증:
  - 파형 + 스펙트로그램: `shots/leaves_before_after_spectrogram.jpg`(`tools/plot_leaves.py`). 이전은 2~16 kHz 띠와 돌풍 덩어리이고, 이후는 1~6 kHz에 몰린 촘촘한 접촉 알갱이다.
  - 단위 테스트 `[b1]`: 무게중심 1.5~5.5 kHz, windy RMS > 2.5 × calm.
- WAV(커밋 안 함, PM 처리 전까지 보관): `%LOCALAPPDATA%\YunReal\phase_b1_wav\leaves_{before,after}_{calm,breeze,windy}.wav`.

## 그래픽 요청

### ECR-G15 `MeshRenderer.part_materials`
- 규칙은 `FoliageSpecies.part_materials`와 같다. `part`는 glTF 재질 이름, 메시 이름 또는 `#i`이고, 앞 16개를 `material` 위에 순서대로 적용한다. 맞지 않는 항목은 메시+항목별로 한 번 경고한다. 장면이 바뀌면 경고 목록을 비운다.
- 검증 변형(`b1_g15_all`):
  - `jeju_environment`에 `basalt` → 높이 블렌드 재질(`terrain_blend_height_m 0.45`, `parallax_depth_m 0.035`, 16단계, 알베도 휘도로 만든 높이 맵)을 건다.
  - `window_glow` → 인테리어 재질을 건다.
  - 창 판 엔티티 18개(`interior` 태그)는 뺀다.
- 결과(`shots/g15_part_materials_before_after.jpg`, 1920×1080):
  - 창 인테리어는 엔티티 18개 판과 같은 그림이다.
  - 바위·돌담·오두막 벽·돌하르방 밑동에 지형 높이 블렌드 띠가 생기고, POM이 동작한다.
  - 경고·Vulkan 오류 0, 검증 레이어 로드.
- 오너 판단 필요: `basalt` 재질을 돌담·오두막 벽·돌하르방이 함께 쓴다. 그래서 0.45 m 블렌드가 벽 밑동에도 밝은 띠로 나온다. 바위만 원하면 glTF에서 재질 이름을 나누면 된다.

### ECR-G14 프로브 GI 그늘 톤
- `probe_gi_ground_bounce`: DDGI·해시 캐시 광선이 지형에 맞았을 때 쓰는 알베도의 배율이다.
- `probe_gi_tint`: 프로브 조도에 곱하는 색이다.
- `probe_gi_ibl_mix`: 프로브 가중치 `gi.a`를 (1 − mix)로 줄여 그만큼 IBL 환경광을 남긴다.
- 전후: `shots/g14_probe_gi_tone_before_after.jpg`(세기 1 기본 vs. bounce 2·tint (1.08,1,0.9)·ibl_mix 0.35), `shots/g14_hdri_vs_tone.jpg`(HDRI 환경광 vs. 새 톤).
- 그늘의 푸른 기운이 줄고 따뜻해진다. 대신 현무암이 회색으로 밝아져 대비가 줄어 보이므로 값 선택은 오너 판단이다.

### ECR-G16 rock_detail 거리·면적 페이드 + 띠 톤 버그
- 근본 원인: `apply_rock_detail`의 층리 띠 톤 `albedo *= lerp(0.82, 1.12, tone)`이 강도(`rock_detail`)와 가파름·페이드 가중치를 곱하지 않았다. 그래서 0.4에서도 1.0과 같은 ±15% 등고선 띠가 화구벽 전체에 나왔다. 이제 다른 항처럼 `lerp(1, band_tone, s)`로 적용한다.
  - 영향: rock_detail을 켠 장면에서 강도 < 1 또는 경사 전이 구간만 바뀐다. 끈 장면은 그대로다.
- 추가 옵션:
  - `rock_detail_fade_distance_m`: fade~2×fade 거리에서 지운다.
  - `rock_detail_patchiness`: 약 15~40 m 잡음으로 일부 면적만 남긴다.
- 결과(`shots/g16_rock_detail_fade_before_after.jpg`): 백록담 테두리·위 시점에서 등고선 띠가 사라졌다. 화소 차이 평균은 띠 톤 수정만으로 7.8/255(19~26% 화소 변화), 페이드·패치까지 더하면 4/255를 더 줄였다.

### ECR-G17 56° 경사 폭포
- 게임의 `build_waterfall`(시트를 지형 위 0.35 m, `foam_depth_m 0.4`)을 그대로 다시 만들어 촬영했다(`shots/g17_waterfall_contact_foam.jpg`).
- 접촉 포말은 장면 깊이와 시트 깊이의 차이가 `foam_depth_m`보다 작은 곳을 칠한다. 시트가 벽에 0.35 m로 붙어 있으니 시트 전체가 포말 띠 안에 들어가 불투명 크림색이 된다.
- `foam_depth_m 0.12`이면 물줄기 결과 반투명 틈이 보인다. 하지만 완만한 경사면을 덮는 넓은 한 장 시트라서 여전히 밝은 막대로 읽힌다.
- 권장:
  - 수직에 가까운 절벽(섭지코지 주상절리 등)에 쓴다.
  - 경사면에 둘 때는 `foam_depth_m ≤ 띄운 높이/3`, `width_m` 좁게, `opacity` 0.4 이하로 한다.
- 엔진 변경은 하지 않았다. 경사 캐스케이드용 가닥 모델은 IMPOSSIBLE.md에 킬로 기록했다.

### ECR-G18 절차 데칼 얼룩색
- `Decal.stain_color`(선형 알베도) / `stain_mix`(0~1): 절차 패턴 알베도를 `lerp(패턴, stain_color, mix)`로 바꾼다. 상수 버퍼에 float4 하나를 더했다(224 → 240 B).
- 결과: `shots/g18_decal_stain_before_after.jpg`(물 얼룩 백화 0.65, 때 녹물 0.45). 어두운 현무암 위에서 얼룩이 보인다.

## 오디오 요청

### ECR-A01 메시·지형 음향
- `AcousticGeometry::build(boxes, meshes)`: 박스 뒤에 `AcousticMesh`(월드 삼각형, 흡음·투과)를 같은 BVH에 넣는다. 표면 id는 박스 먼저, 그다음 메시다.
- 런타임(`runtime_audio.cpp update_acoustic_meshes`):
  - 청취자 `acoustics`가 켜졌을 때만 동작한다.
  - 정적 `mesh`/`convex` 콜라이더(MeshRenderer 충돌 모델 × 월드 행렬)와 `generate_collider` 지형(한 변 256칸 이하, 흡음 0.3, 투과 -60 dB)을 모은다.
  - 60프레임마다 서명을 검사하고, 40만 삼각형 상한을 둔다.
- 지면 처리: 메시에서 |n.y| > 0.7인 면을 위에서 맞힌 광선은 '지면'으로 친다. 부피·반사 추정에는 쓰고, 둘러싸임과 초기 반사 탭에서는 뺀다. 그래서 열린 지형은 자유 음장으로 남는다(박스만 있는 장면은 이전과 같다).
- 회절: 메시가 막으면 경로를 따라 24점에서 위쪽 표면 높이를 구한다. 가장 높은 능선(±0.5칸을 16등분해 정밀화, +0.3 m)과 떨어진 두 번째 능선을, 경로를 가로지르는 ±8 m 수평 가장자리로 써서 1·2가장자리 Maekawa 회절을 계산한다.
- 콜라이더 음향 재질: `Collider.acoustic_absorption`(0.1), `acoustic_transmission_db`(-30). 기본값이 이전 상수와 같다.
- 테스트 `[a01]`:
  - 40×40 m 지면 + 6 m 능선에서 열린 들판의 둘러싸임은 0.15 미만이다.
  - 능선 뒤 음원은 회절해 위쪽(> 3 m)에서 들린다.
  - 회절 이득은 흙 투과(-60 dB)보다 10배 이상 크다.

### ECR-A02 지형 레이어 발걸음
- `TerrainLayer.footstep_hardness`(기본 -1 = 미설정)를 쓴다.
- `AudioEngine::set_surface_hardness_query`로 런타임이 첫 지형의 스플랫 가중 평균을 돌려준다. 경사가 `cliff_slope_threshold`보다 가파르면 절벽 레이어 값을 쓴다. 스플랫·높이는 CPU로 한 번 읽어 캐시한다.
- 어느 레이어도 값이 없으면 호출 결과가 -1이라 클립 값 그대로다.

### ECR-A03 파도 소리 수체
- 위 표 참고. 실측: JejuOlle 장면에는 `jeju_ocean`(무한)과 `baengnokdam_water`(반경 20 m) 두 수체가 있다. 이전 엔진에서는 엔티티 순서상 첫 수체가 해안 음원 6개 모두를 구동했다.

## 성능·회귀

- 1080p(JejuOlle main, 검증 레이어 끔): 4시점(hut_front·spawn·orchard·choga) × 300프레임 × 2라운드, 실행 순서를 바꿔 두 번 측정(`results/perf/`).

| 빌드 | p50 (1차 / 2차) | p95 중앙값 (1차 / 2차) | GPU p50 (1차 / 2차) |
| :--- | :--- | :--- | :--- |
| 수정 전 72bfba8 | 11.93 / 12.37 ms | 14.18 / 13.03 ms | 9.71 / 9.97 ms |
| 수정 후(기본값) | 12.21 / 11.78 ms | 13.24 / 13.96 ms | 10.34 / 9.69 ms |
| 수정 후 + `b1_g15_all`(바위·벽 POM + 창 part_materials, 창 판 18개 제거) | 12.56 ms | 14.02 ms | 10.70 ms |

  - 기본값 차이는 실행 순서에 따라 부호가 바뀌는 잡음 수준이다(평균 12.15 → 12.00 ms). 1080p p50 ≤ 15.0 ms 가드레일 안이다.
  - G15 POM은 `pbr_gbuffer` 0.71 → 1.08 ms(+0.37 ms)다. `basalt`를 돌담·벽 전체가 공유하기 때문이며, 바위만 걸면 줄어든다(선택 기능).
- 기본 꺼짐 확인: 새 필드는 모두 0/-1/빈 값이면 이전 경로다(셰이더 분기가 상수로 꺼지거나 곱이 1). 예외는 G16 띠 톤 수정 하나다. rock_detail을 켠 장면의 강도 < 1 부분만 바뀌는 의도된 버그 수정이다.
- 검증 레이어 오류: 모든 캡처에서 0(`summary.json` `vulkan_errors 0`, `validation_layer_loaded true`).
- 테스트: `scripts/build.ps1 -Preset windows-msvc-debug -Test`.
  - 1~611번: 이 작업 공간에 `sdk/ts/node_modules`(tsc)가 없어서 스크립트 테스트 30개가 SDK를 찾지 못해 0.05 s에 실패했다(환경 문제). `npm ci` 뒤 `yr_scene_script_tests` 74개를 다시 돌려 전부 통과했다(D1 d.ts 일치 포함). 나머지는 모두 통과했다.
  - 612~808번(197개): 196 통과. 실패 1개는 작업 전부터 실패하던 `Terrain G-Buffer pass fits the 1080p budget`(3.22 ms > 2.0 ms 테스트 장면, 다른 플레이어와 GPU 공유)이다.
  - 새 테스트: `[epoch]`(R01), `[a01]`(메시 음향), `[b1]`(leaves). `[audio]` 37개 전부 통과.
