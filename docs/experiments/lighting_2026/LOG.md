# 2026 차세대 조명 (항목 174): 프로브 오클루전 GI + ReSTIR DI 다중 광원

시작점 `origin/main` 1585788. 측정 장비 RTX 3070 Laptop, 1080p. 킬·보류한 접근: [`IMPOSSIBLE.md`](IMPOSSIBLE.md).

## 결론

| 목표 | 결과 | 판정 |
|---|---|---|
| A. 프로브 GI (굽기 없음, 빛 샘 차단) | 3캐스케이드 스크롤 DDGI + Chebyshev 가시성 + 프로브 이동. 실내 창·문 빛 샘 없음, 붉은 벽 색 번짐. **1.15~1.42 ms**(실험실, 업샘플 몫 포함), 경로 D **0.90 ms** | 충족(목표 0.8~1.2 ms, 클럭 느린 회차에서 상한 +0.2) |
| B. ReSTIR DI 다중 광원 (그림자 있는 광원 120개, 고정 비용) | 타일 컬링 + RIS 8 + 시간·공간 재사용 + 그림자 광선 + 시간 누적 + À-Trous. **1.15 ms**(업샘플 몫 포함). 그림자 없는 120광원 루프(약 1.8 ms)를 대신하므로 **프레임은 오히려 0.34 ms 빨라짐** | 충족(목표 1.0~1.5 ms) |
| 가드레일: 1080p p50 ≤ 15.0 ms | 경로 D12 끔 12.10 / 12.30 ms(기준 실행 파일 12.06 / 12.88), 프로브 GI 켬 13.09 / 13.54 ms | 충족 |
| 가드레일: 검증 오류 0 | 검증 레이어로 실험실 3변형 + 경로 D GI 2앵글: 전부 0 | 충족 |
| 가드레일: 기존 장면 회귀 없음 | 두 기능 기본 꺼짐. 경로 D12 화면 기준 대비 1 LSB 차이 163 / 98 px, 기준끼리 두 번 찍어도 173 / 212 px → 실행 간 잡음과 구별 안 됨 | 충족 |

3방향 비교(설계 메모의 1·2·3순위)는 아래 "비교" 절. 표면 해시 캐시는 화면 직접 사용 용도로 **킬**, ReSTIR 재사용 없는 단일 패스 RIS도 기본값으로는 **킬**(비교용 옵션으로만 남김).

## 구조

`RtLightingPipeline`(`engine/render/rt_gi/src/rt_lighting_*.cpp`, 공개 헤더 `yunreal/render/rt_lighting.hpp`)이 RDG 패스 `rt_lighting` 하나를 `deferred_lighting` 앞에 넣습니다. `RtGiPipeline`이 만든 TLAS(`rt_accel_token`)를 읽고 `rt_lighting_token`을 쓰며, `PbrPipeline::set_external_lighting`으로 디퍼드가 두 텍스처를 읽습니다.

- 디퍼드 쪽(`shaders/pbr/deferred_lighting.slang`, 바인딩 21·22): 프로브 조도는 IBL 확산 조도를 커버리지만큼 대신하고, IBL 스페큘러도 "프로브 조도 / IBL 조도" 비율로 가립니다(실내가 하늘을 비추지 않게). 다중 광원 결과는 직접광에 더하고 그림자 없는 점광 루프를 건너뜁니다. 플래그가 없으면 셰이더 경로가 이전과 같습니다.
- 프로브 GI(`shaders/rt/ddgi_*.slang`): 16×8×16 프로브 × 3캐스케이드(간격 s, 4s, 16s) = 6144개, 토로이드 저장(월드 태그로 새 프로브 판별), 프레임마다 절반(64광선, 구면 피보나치 + 프레임별 무작위 회전)을 추적합니다. 광선 히트는 태양(그림자 광선) + RIS로 고른 점광 1개(후보 8, 그림자 광선) + 지난 프레임 프로브(다중 바운스). 갱신은 팔면체 조도 6×6, 거리 모멘트 14×14(cos^30), 히스테리시스 0.95(큰 변화 0.75). 샘플은 표면 바이어스(0.3 s, 법선 0.2 + 시선 0.8), wrap 코사인, Chebyshev³, 0.2 미만 가중치 크러시, 캐스케이드 경계 블렌딩.
  - **프로브 이동**(Majercik 2021): 뒷면을 25% 넘게 본 프로브는 가장 가까운 뒷면 너머로, 앞면에 0.25 s보다 가까우면 가장 먼 방향으로 옮기고, 여유가 생기면 격자점으로 되돌립니다(최대 0.45 s). 오프셋은 상태 버퍼 y의 10비트 × 3에 넣어 메모리 증가가 없습니다.
  - **셀 중심 배치**: 프로브를 `(w + 0.5) × s`에 둡니다. 정수 좌표 바닥(y = 0)·벽이 프로브를 정확히 지나가면 그 프로브가 반은 뒷면·반은 앞면을 봐 바닥 전체에 검은 얼룩이 생겼습니다(실험실 외부 바닥에서 확인, 이 변경으로 사라짐).
- ReSTIR DI(`shaders/rt/restir_*.slang`): 16×16 타일마다 최소·최대 깊이로 만든 월드 AABB와 광원 범위 구를 검사해 최대 64개 목록(풀 해상도 타일) → 반해상도 픽셀마다 RIS 후보 8개(목표 = 확산 조도 휘도, 싼 근사), 당선 표본에 가시성 광선 1개(발광 구 위의 점, 셰이딩과 같은 점) → 시간 재사용(속도 재투영, 거리 8%·노멀 0.8 검사, M 상한 20×) → 공간 재사용 3탭(반경 1.5~12 저해상도 px, 거리 10%·노멀 0.9) → 셰이딩(전체 GGX + 잎 투과, 그림자 광선 1개, 반사율로 나눠 디모듈레이트) → 시간 누적(α 0.2, 3×3 평균 ± 3σ 클램프) → 5×5 B3 À-Trous 2회(거리·노멀^16·휘도 가중) → 업샘플에서 풀 해상도 반사율을 곱함.
- 반해상도 + 업샘플(`shaders/rt/rtl_upsample.slang`): 프로브 샘플과 ReSTIR 전체를 960×540에서 하고, 풀 해상도 패스 하나가 2×2 저해상도 이웃을 쌍선형 × 거리 × 노멀^8로 섞어 두 결과를 함께 올립니다.
- 비교용 표면 해시 캐시(`shaders/rt/hc_*.slang`, `probe_gi_method: 1`): 2^18 셀 월드 해시(셀 크기는 거리에 따라 2배씩, 조회점을 표면 쪽으로 반 셀 밀어 얇은 벽 양면을 분리), 4×4 픽셀당 코사인 광선 1개, 셀 평균(표본 상한 96), 120프레임 안 쓰인 셀 제거.

ECS·스키마: `PostProcessVolume.probe_gi_enabled/_spacing_m/_intensity/_rays/_method`, `many_lights_enabled/_candidates/_reuse`, `PointLight.source_radius/flicker`. 문서 `docs/architecture/03-ecs-and-scene-schema.md`.

## 측정 1: 실험실 장면

`scenes/lighting_lab.yun.scene.json`(`tools/make_lab_scene.py`로 생성): 창·문 있는 방(두께 0.2 m 벽, 붉은 벽), 기둥·상자 마당, 점광 120개(가로등 100 + 횃불 8(깜빡임) + 화로 12 + 촛불 4). 낮(태양 90000 lx), 밤(`steps/patch_night.json`: 태양 300 lx 푸른빛, 하늘 0.015, 노출 2.5).

`mcp_bench.py`, 120프레임 p50, 3회(변형을 번갈아), 결과 [`results/bench_lab.bench.json`](results/bench_lab.bench.json). 이 회차는 GPU 클럭이 낮았습니다(같은 `day_off`의 디퍼드가 앞 회차 2.49 → 3.13 ms).

| 변형 | p50 (ms) | GPU | 디퍼드 | GI 패스 | ReSTIR 패스 | 업샘플 |
|---|---|---|---|---|---|---|
| 낮, 끔(IBL) | 6.84 | 5.53 | 3.13 | | | |
| 낮, DDGI | 8.58 | 6.98 | 3.18 | 1.20 | | 0.22 |
| 낮, 해시 캐시 | 7.53 | 6.04 | 3.23 | 0.18 | | 0.23 |
| 밤, 끔(그림자 없는 120광원 루프) | 6.79 | 5.69 | **2.64** | | | |
| 밤, RIS만(재사용 없음) | 6.23 | 5.26 | 0.83 | | 0.83 | 0.20 |
| 밤, ReSTIR | **6.45** | 5.31 | 0.82 | | 0.95 | 0.20 |
| 밤, ReSTIR + DDGI | 7.57 | 6.40 | 0.82 | 1.20 | 0.93 | 0.21 |

- 패스별(ReSTIR, 밤): 컬링 0.14, 초기 0.15, 공간 0.14, 셰이딩 0.08, 시간 누적 0.06, À-Trous 2회 0.38. DDGI: 추적 0.33, 거리 갱신 0.32, 조도 갱신 0.27, 샘플 0.28(이 회차), 앞 회차(클럭 정상)는 DDGI 0.97 + 업샘플 0.18 = 1.15, ReSTIR 1.08 + 0.17 = 1.25 ms.
- 최적화 경과: 첫 구현(풀 해상도, 전체 BRDF 목표, À-Trous가 G-버퍼 노멀을 읽음)은 ReSTIR 4.06 ms, DDGI 샘플만 0.71 ms였습니다. 반해상도 + 싼 RIS 목표 + 저해상도 기하 버퍼 + 업샘플 공유로 ReSTIR 1.1, DDGI 1.15 ms가 됐습니다.

## 측정 2: 경로 D12 가드레일

`steps/bench_pathd.json`: 300프레임 p50, 3회, 기준 실행 파일(1585788 릴리스 빌드, 별도 작업 트리)과 번갈아. 결과 [`results/bench_pathd.bench.json`](results/bench_pathd.bench.json).

| 변형 | 회차별 p50 (ms) | 중앙값 |
|---|---|---|
| 기준 1585788, 플레이어 | 12.06 / 12.38 / 8.97* | 12.06 |
| 이번 빌드, 기능 끔 | 11.89 / 12.17 / 12.10 | 12.10 |
| 이번 빌드, 프로브 GI 켬 | 9.52* / 13.36 / 13.09 | 13.09 |
| 기준, review_cam | 12.88 / 12.19 / 12.89 | 12.88 |
| 이번 빌드, 끔, review_cam | 12.30 / 12.05 / 12.70 | 12.30 |
| 이번 빌드, GI 켬, review_cam | 13.54 / 13.35 / 14.68 | 13.54 |

\* 첫 회차 클럭 변동. 경로 D에서 DDGI 패스 0.75 + 업샘플 0.16 = 0.90 ms(잎은 TLAS에 없어 추적이 가벼움). 경로 D는 점광이 없어 ReSTIR는 해당 없음.

- 비트 동일: `steps/pathd_capture.json`을 기준·이번 실행 파일로 찍어 비교. 차이 픽셀(모두 1 LSB) 플레이어 163, review 98. 기준을 한 번 더 찍은 것과 기준의 차이가 173 / 212 px라, 실행 간 잡음(TAA·바람 시간) 범위입니다. 코드상으로도 둘 다 꺼지면 파이프라인을 만들지 않고 디퍼드 플래그·점광 루프가 그대로입니다.
- AI 슬라이스(MS1 9/12/10): 슬라이스 자산이 이 작업 공간에 없어 다시 렌더하지 못했습니다. 기능이 기본 꺼짐이고 위처럼 꺼진 경로가 기준과 같으므로 회귀 경로가 없다고 판단했습니다.
- 경로 D에 GI를 켜도 실사도 변화는 작습니다(바위 그늘이 약간 밝아짐, [`shots/pathd_d12_off_vs_ddgi.jpg`](shots/pathd_d12_off_vs_ddgi.jpg)). 잎·풀이 TLAS에 없어 숲 그늘의 간접광 차폐는 아직 GTAO 몫입니다(남은 문제).

검증: `steps/validation.json`(검증 레이어 켬, 60프레임): 해시 캐시, RIS, ReSTIR + DDGI, 경로 D GI 2앵글 모두 `validation_errors` 0. 스모크·비교 캡처도 `--validation`으로 찍었고 stderr 로그가 비어 있습니다.

## 비교: 무엇을 쓰고 무엇을 버렸나

화면: [`shots/gi_day_ibl_ddgi_hash.jpg`](shots/gi_day_ibl_ddgi_hash.jpg), [`shots/many_lights_loop_ris_restir.jpg`](shots/many_lights_loop_ris_restir.jpg), [`shots/night_restir_ddgi_vs_hash.jpg`](shots/night_restir_ddgi_vs_hash.jpg), [`shots/restir_vs_reference_crop.jpg`](shots/restir_vs_reference_crop.jpg).

| 방식 | 비용(1080p) | 화질 | 판정 |
|---|---|---|---|
| 캐스케이드 프로브(DDGI) | 1.15~1.42 ms | 부드럽고 안정. 방 안이 창·문으로 들어온 빛만으로 어두워지고 붉은 벽 색이 바닥·상자로 번짐. 프로브 이동·셀 중심 배치 전에는 천장·바닥 얼룩이 있었음 | **채택**(기본값) |
| 표면 해시 캐시 | 0.40 ms | 빛 샘은 없지만 4×4 픽셀당 광선 1개라 셀마다 표본이 적어 벽·바닥에 얼룩 잡음(밤에 특히 심함). 메시 히트 노멀이 없어 다중 바운스 조회가 자주 빗나감 | 화면 직접 사용 **킬**, 2차 바운스 캐시 용도로만 가치 |
| 그림자 없는 점광 루프(기존) | 디퍼드 안 약 1.8 ms(120개) | 그림자 없음. 밤 실내가 벽 너머 가로등에 환하게 켜짐(빛 샘) | 기본 꺼짐 시의 기존 동작 |
| RIS 단일 패스(재사용 없음) | 1.03 ms | 그림자 형태는 맞지만 거친 잡음 | 기본값 **킬**(`many_lights_reuse: false`로 비교용) |
| ReSTIR DI(시공간 재사용) | 1.15 ms | 기준(타일 광원 전부에 그림자 광선)과 거의 같은 부드러운 그림자, 잡음 적음 | **채택** |

ReSTIR 정확도 확인: 셰이딩 패스를 "타일의 모든 광원에 그림자 광선"으로 바꾼 기준 영상과 비교했습니다. 처음에는 RIS 단일 패스에서 가로등 밑에 큰 검은 네모가 보였는데, 기준에는 없었습니다. 원인은 초기 가시성 광선이 발광 구 중심을 겨눈 것이었습니다(기둥 꼭대기 0.15 m 위 광원은 중심만 보면 기둥에 가리지만, 반지름 0.12 m 구의 옆면은 보임). 셰이딩과 같은 구 표면 점을 쓰도록 고쳤습니다.

## 테스트

- 새 단위 테스트 `tests/unit/rt_gi/test_rt_lighting.cpp`(GPU, `[rt_lighting]`): 기본값이면 토큰·텍스처가 없고 패스를 넣지 않음, DDGI·해시 캐시 둘 다 슬래브 밑 바운스(커버리지 > 0.25)·붉은 벽 쪽 색 번짐·NaN 없음, ReSTIR(재사용 켬·끔) 슬래브 위 점광의 그림자(그늘 < 양지 × 0.2).
- 전체: `scripts/build.ps1 -Preset windows-msvc-debug -Test` → 789개 중 788개 통과(새 테스트 3개 포함). 실패 1개는 기존부터 실패하던 "Terrain G-Buffer pass fits the 1080p budget"(지형 2.0 ms 시험). `/W4 /WX` 경고 0.

## 남은 문제

- 메시 히트 노멀을 읽지 않습니다(`n = -d`). 프로브 광선의 직접광 코사인과 해시 캐시 조회가 근사입니다. 정점 버퍼 조회를 넣으면 정확해집니다.
- 잎·풀(GPU 인스턴싱 잎)은 TLAS에 없어 숲 장면에서 프로브 GI가 수관 차폐를 모릅니다.
- ReSTIR 공간 재사용은 편향형(가시성 없이 합침)입니다. 기준 영상과 눈에 띄는 차이는 없었지만 그림자 경계가 약간 부드러워질 수 있습니다.
- ReSTIR 목표 함수가 확산만 봐서, 매끈한 금속의 점광 하이라이트는 표본이 덜 갑니다(셰이딩은 전체 BRDF라 편향은 아님).
- 이 노트북 GPU는 회차마다 클럭이 20~25% 흔들립니다. 수치는 같은 세션 번갈아 측정의 중앙값입니다.

## 참고 문헌 (원리만, 코드 미참조)

UE5 Lumen·MegaLights 코드나 문서는 보지 않았고, 외부 코드를 가져오지 않았습니다(새 서드파티 고지 없음).
- Majercik, Guertin, Nowrouzezahrai, McGuire. "Dynamic Diffuse Global Illumination with Ray-Traced Irradiance Fields". JCGT 8(2), 2019.
- Majercik, Marrs, Spjut, McGuire. "Scaling Probe-Based Real-Time Dynamic Global Illumination for Production". JCGT 10(2), 2021(프로브 이동).
- Bitterli, Wyman, Pharr, Shirley, Lefohn, Jarosz. "Spatiotemporal Reservoir Resampling for Real-Time Ray Tracing with Dynamic Direct Lighting". SIGGRAPH 2020.
- Talbot, Cline, Egbert. "Importance Resampling for Global Illumination". EGSR 2005(RIS).
- Dammertz, Sewtz, Hanika, Lensch. "Edge-Avoiding À-Trous Wavelet Transform for Fast Global Illumination Filtering". HPG 2010.
- Binder, Fricke, Keller. "Massively Parallel Path Space Filtering". 2019; Gautron. "Real-Time Ray-Traced Ambient Occlusion of Complex Scenes using Spatial Hashing". SIGGRAPH Talks 2020(해시 캐시 원리).
- Keinert et al. "Spherical Fibonacci Mapping". SIGGRAPH Asia 2015; Shoemake. "Uniform Random Rotations". Graphics Gems III, 1992.

## 재현

```powershell
. .\scripts\vulkan_env.ps1
python -P docs/experiments/lighting_2026/tools/make_lab_scene.py
python -P docs/experiments/lighting_2026/tools/rtl_mcp.py docs/experiments/lighting_2026/steps/compare.json --validation
python -P docs/experiments/cheap_fake_rendering/tools/mcp_bench.py docs/experiments/lighting_2026/steps/bench_lab.json --runs 3 --out docs/experiments/lighting_2026/out
python -P docs/experiments/lighting_2026/tools/bench_summary.py docs/experiments/lighting_2026/out/bench_lab.bench.json
```
경로 D 비교는 `steps/bench_pathd.json`(기준 실행 파일을 `../lighting-2026-base`에 둔 구성)과 `steps/pathd_capture.json`(`$WHO`를 base/new로 바꿔 실행).
