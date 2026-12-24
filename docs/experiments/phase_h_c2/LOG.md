# Phase H-c2 기록 — 공식 텍스트 인코더, 프롬프트 임베딩 캐시, AI SBOM 릴리스 게이트 (2026-12-25)

- 장비: Ryzen 7 5800H(AVX2), RAM 27.9 GB(실행 전 여유 14.3~15.8 GB), RTX 3070 Laptop 8 GB, Windows 11, MSVC 19.51.
- 원시 수치: [`results/hc2_metrics.json`](results/hc2_metrics.json). 캡처 도구: [`tools/capture_hc2.py`](tools/capture_hc2.py). 한계: [`IMPOSSIBLE.md`](IMPOSSIBLE.md).
- 캡처: `%LOCALAPPDATA%\YunReal\phase_h_shots\hc2_*`, 대표 그림 [`shots/hc2_official_encoder_walk_slip_fall.jpg`](shots/hc2_official_encoder_walk_slip_fall.jpg). Built with Meta Llama 3.

## 1. 바뀐 것

- H-c의 제3자 경량 텍스트 어댑터와 그 전용 임베딩 모델을 `packs.json`, `motion_gen.py`, 검사 도구, 라이선스 고지, 문서에서 제거하고 캐시 파일을 지웠습니다.
- 텍스트 인코더는 Kimodo v1.2의 `LLM2VecEncoder` 하나입니다(`meta-llama/Meta-Llama-3-8B-Instruct` `8afb486c` + LLM2Vec `mntp`/`mntp-supervised`, `TEXT_ENCODER_DEVICE=cpu`, bf16).
- 소유자의 승인이 반영되어 공식 다운로드가 **한 번의 시도로 성공**했습니다. 이 저장소 접근에만 Hugging Face 라이브러리의 저장된 로그인을 암묵적으로 썼고, 토큰은 읽거나 기록하지 않았습니다. 어댑터는 익명으로 받았습니다.
- 게시된 `adapter_config.json`은 Hub id를 가리켜 오프라인에서 열리지 않으므로, 로컬 Llama 경로로 바꾼 사본(`text_encoders/mntp_local`)을 만들고 원격 코드를 가리키는 `auto_map`은 제거합니다.
- 구현 중 결함: `fetch_text_encoder.py`가 `motion_gen`을 가져올 때 오프라인·토큰 차단 환경 변수까지 함께 설정되어 동작할 수 없었습니다. 차단을 생성 함수 안으로 옮기고 회귀 시험을 추가했습니다.
- 동등성: 업스트림 로딩 경로의 임베딩과, 직접 `기반 → MNTP 1회 병합 → supervised`로 만든 임베딩이 코사인 1.000000, 최대 차 0.0000으로 같았습니다(`peft_config` 경고가 있어도 MNTP가 두 번 적용되지 않음).

## 2. 실추론 (4.0 s / 120프레임, DDIM 50, fp32 확산)

| 실행 | 캐시 | 인코더 로드 | 인코딩 | 확산(GPU) | 전체 | 피크 RSS / 커밋 (MB) | VRAM 할당 / 예약 (MiB) | `nvidia-smi` 총 피크 |
| :--- | :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| walk | 끔 | 55.7 s | 9.7 s | 8.8 s | 78.6 s | 15,209 / 22,696 | 1,155 / 1,186 | 2,169 MiB |
| walk | 첫 실행 | 54.5 s | 9.5 s | 4.0 s | 72.5 s | 15,208 / 22,697 | 1,155 / 1,186 | 1,812 MiB |
| slip | 첫 실행 | 53.7 s | 10.2 s | 3.8 s | 71.9 s | 15,212 / 22,695 | 1,155 / 1,186 | 1,682 MiB |
| fall | 첫 실행 | 55.5 s | 9.7 s | 4.0 s | 74.6 s | 15,208 / 22,696 | 1,155 / 1,186 | 1,879 MiB |
| walk | 적중 | 0 s | 0 s | 3.6 s | 18.8 s | 2,832 / 5,314 | 1,155 / 1,186 | 1,704 MiB |
| slip | 적중 | 0 s | 0 s | 3.5 s | 16.8 s | 2,832 / 5,313 | 1,155 / 1,186 | 1,704 MiB |
| fall | 적중 | 0 s | 0 s | 3.5 s | 16.7 s | 2,832 / 5,314 | 1,155 / 1,186 | 1,704 MiB |

- **VRAM < 3 GB 확인**: 유휴 데스크톱(~350 MiB)을 포함한 총 피크도 2,169 MiB입니다.
- 캐시 끔 / 첫 실행 / 적중의 관절 위치 차이는 **0.0 m**입니다.
- 모션: walk 6.73 m 이동, slip 손 높이 1.72 m(균형 잡기), fall 골반 1.00 → 0.15 m.

### 양자화 (`--quant`, bitsandbytes 0.51.0 MIT, Windows CPU에서 동작 확인)

| 모드 | 로드 | 2개 프롬프트 인코딩 | 피크 RSS / 커밋 (MB) | bf16 대비 코사인 (걷기 / 빈 프롬프트) |
| :--- | ---: | ---: | ---: | ---: |
| none(bf16, 기본) | 48.4 s | 7.7 s | 15,209 / 22,714 | — |
| int8 | 97.2 s | 22.4 s | 17,987 / 30,182 | 0.9965 / 0.9857 |
| nf4 | 117.4 s | 28.6 s | 18,541 / 26,209 | 0.9524 / 0.9342 |

양자화는 돌아가지만 이 PC에서는 RAM·시간 모두 나빠서 기본값은 bf16입니다.

### 디스크

Llama 3 가중치 16.07 GB(측정 후 삭제), LLM2Vec 어댑터 0.34 GB, Kimodo 가중치 1.13 GB, venv 7.05 GB, 임베딩 캐시 68 KB. `yunreal setup --packs motion`은 17개 파일 1,478.0 MB이며 새 고정값으로 `--verify` 17/17 통과.

## 3. 임베딩 캐시

`packs/motion/tools/embed_cache.py`: 프롬프트·리비전·정밀도·양자화를 키로 `.npy`(`allow_pickle=False`) + SHA-256 `.json`. 저장소 밖 `%LOCALAPPDATA%\YunReal\motion_embed_cache`. 단위 시험 `motion_embed_cache_selftest`(ctest, numpy만 필요): 키 분리, 손상·pickle 거부, 저장소 경로 거부, 적중 시 인코더 미로드, `--no-embed-cache`에서 재로드 없음(구현 중 실제로 발생해 확산 도중 Llama를 다시 올리던 결함).

## 4. AI SBOM과 릴리스 게이트

- `packs.json` 9개 팩 전부에 `code_license`, `weights_license`, `base_model`, `distilled_from`, `commercial_tier`를 채웠습니다(스키마 `schemas/yun.packs.schema.json`). 다운로드 가능한 6개는 `production`, 리비전이 없는 `planned` 3개는 `experimental_only` + `unverified`입니다.
- `yunreal setup --verify`: 요청한 팩(없으면 설치된 팩)이 차단 대상이면 종료 코드 5. 필드 누락·모르는 값은 매니페스트 오류(2).
- `yunreal_cli pak cook`: `engine/vfs`의 `ReleaseGate`가 `cook_pak` 안에서 검사합니다. 매니페스트가 없거나 항목이 불완전하면 실패, 가중치 파일은 등록·릴리스 가능·재배포 가능 팩이 아니면 거부, `<파일>.ai.json`이 가리키는 팩이 차단 대상이거나 모르는 팩이면 거부. 거부되면 `.pak`을 쓰지 않고, 우회 플래그는 없습니다.
- 확인 출처: 고정 리비전의 Hugging Face 모델 카드, GitHub `LICENSE`, Meta `llama3/LICENSE`(2024-04-18), NVIDIA Open Model License(2025-10-24). 추론한 항목은 각 항목의 `note`에 "inferred"로 적었습니다.

## 5. 검증

| 항목 | 결과 |
| :--- | :--- |
| Debug 빌드 (`/W4 /WX`) | 성공. 엔진·앱·테스트 경고 0(서드파티 경고만) |
| Debug `ctest` 1,150개 | **1,147 통과, 0 실패, 3 건너뜀**(선택 Steam Audio). 1~575, 576~1150 두 묶음으로 실행. 둘째 묶음의 53개 실패는 새 워크트리에 `sdk/ts/node_modules`가 없어서였고, `npm ci` 뒤 53개만 다시 돌려 전부 통과 |
| 지형 G-Buffer 타이밍 시험 | 이번에는 통과(29.4 s) |
| Vulkan 검증 오류 (캡처 세션) | 0 |
| `yunreal setup --self-test` / `check_packs.py` / 라이선스 검사 | 전부 통과 |
| CLI `pak cook` 실측 | `mesh-gen` 사이드카가 있으면 차단(종료 코드 1, `.pak` 없음), 없으면 성공 |
| `fetch_text_encoder.py` 실측 | 승인된 로그인: 내려받기 + SHA-256 7개 통과 후 삭제. 익명: 종료 코드 4와 안내 |

렌더·런타임 코드 변경이 없어(`engine/vfs`의 쿠킹 게이트와 CLI, Python, 문서) `perf_gate`는 돌리지 않았습니다. 기능 기본 꺼짐 0픽셀: 셰이더·`engine/render` 변경 0줄.

## 6. 써 보는 법

[`packs/motion/README.md`](../../../packs/motion/README.md).

```powershell
yunreal setup --packs motion                        # 동의 입력: accept motion
$PY = "$env:LOCALAPPDATA\YunReal\models\kimodo-soma-rp-v1.2\env\motion\Scripts\python.exe"
& $PY -P packs/motion/tools/fetch_text_encoder.py   # Meta 승인 후, ~16 GB
& $PY -P packs/motion/tools/motion_gen.py --prompt "A person trips and falls." --out build/fall.npz
& $PY -P packs/motion/tools/fetch_text_encoder.py --delete   # 캐시한 프롬프트는 계속 동작
yunreal setup --verify --packs motion
```
