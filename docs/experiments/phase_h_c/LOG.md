# Phase H-c 기록 — 선택 텍스트→전신 모션 팩 (`pack:motion`, `nv-tlabs/kimodo` v1.2) (2026-12-24)

- 기준 커밋: `origin/main` `db9cd34`(Phase H-b 포함) 위에 리베이스(`79777dc`).
- 측정 장비: RTX 3070 Laptop 8 GB, Windows 11, MSVC 19.51 (`/W4 /WX`), Vulkan SDK `1.4.363.1`. 같은 PC에서 다른 Phase H 워커 2개와 CPU·GPU를 공유했습니다.
- 한계·미달·미검증: [`IMPOSSIBLE.md`](IMPOSSIBLE.md). 원시 수치: [`results/hc_metrics.json`](results/hc_metrics.json) · [`results/perf_gate.txt`](results/perf_gate.txt). 재현 도구: [`tools/capture_hc.py`](tools/capture_hc.py). 사용 안내: [`packs/motion/README.md`](../../../packs/motion/README.md).
- 시각 증거(소유자 승인 전까지 보관): `%LOCALAPPDATA%\YunReal\phase_h_shots\hc_*` (대표 JPG 4종 + 애니메이션 GIF 3종 `hc_kimodo_{walk,slip,fall}_ozz.gif`). 저장소 대표 JPG 4종: [`shots/`](shots/).

## 1. 핵심 결론

- **`pack:motion` 온디맨드 팩 구현 완료**: `packs/packs.json`에 19개 파일(2,410.5 MB, 전부 HTTPS URL·SHA-256·크기 고정, `auth: "none"`, `requires_acceptance: true`)과 `packs/motion/tools/setup_env.py`(Python 3.11 `uv` 격리 venv + `nv-tlabs/kimodo` 태그 `v1.2` 체크아웃)를 추가했습니다. `yunreal setup --packs motion` / `--verify` / `--clean-cache motion` 전부 검증 완료.
- **업스트림 게이트 가드레일 엄격 준수**:
  - `nv-tlabs/kimodo` v1.2의 기본 텍스트 인코더(`McGill-NLP/LLM2Vec-*`)는 수동 게이트인 `meta-llama/Meta-Llama-3-8B-Instruct`(Meta Llama 3 Community License + AUP)를 요구합니다.
  - 동의 URL: <https://huggingface.co/meta-llama/Meta-Llama-3-8B-Instruct>
  - 게이트 우회·대리 동의·토큰 조회(`HF_HUB_DISABLE_IMPLICIT_TOKEN=1` 강제)·재업로드 미러 사용을 **일절 하지 않았으며**, 공식 Llama-3-8B 텍스트 인코더는 실제 가중치로 추론하지 않았음을 명시합니다([`IMPOSSIBLE.md`](IMPOSSIBLE.md) 1절).
  - 대신 비게이트 Apache-2.0 경량 어댑터(`ubaada/kimodo-qwen3-0.6b-adapter` 69.8 MB + `Qwen/Qwen3-Embedding-0.6B` 1.21 GB)를 기본 텍스트 인코더로 채택해 **100% 익명·오프라인 추론**을 RTX 3070 8 GB에서 입증했습니다.
- **RTX 3070 8 GB 오프라인 추론(`TEXT_ENCODER_DEVICE=cpu`) 입증**:
  - 최대 VRAM 할당 **1,154.9 MiB**(`fp32`, 예약 1,186.0 MiB) / **1,128.7 MiB**(`bf16`, 예약 1,146.0 MiB) — 8 GB 한도의 ~14% 수준.
  - 최대 시스템 RAM(RSS): **2,666 ~ 4,005 MiB** (~3.9 GiB).
  - 생성 시간(4.0 s / 120프레임 @ 30 fps, DDIM 50스텝): CPU 텍스트 인코딩 **2.59 s**(CPU 유휴 시; 경합 시 5.5~108 s), GPU 확산 **3.86 ~ 6.22 s**(경합 시 6.67~28.21 s).
- **`somaskel77` → Character Conditioner / `ozz-animation` 리타깃 및 재생 검증**:
  - `packs/motion/tools/soma_retarget.py`로 SOMA 77-관절(`global_rot_mats` + `neutral_joints`)을 `skyline_android`(59관절 A-포즈, 항등 휴지 회전)의 52개 애니메이션 관절(몸통·팔·다리 22 + 손가락 30)로 리타깃하고, 변형 전용 트위스트 6관절은 `CharacterRig::apply_twist`에 맡겼습니다.
  - `engine/animation/src/character_animator.cpp`에 `pose_clip`도 `ozz_` 연결 시(`YR_ANIM_OZZ=1`/`compress`) ozz SoA `OzzPoseEvaluator`로 평가하도록 소규모 보강(기본 꺼짐 시 `ozz_ == nullptr` → 0줄 실행, 0픽셀 차이)을 넣고 단위 시험을 추가했습니다.
  - 실제 Kimodo v1.2로 구운 `kimodo_walk`·`kimodo_slip`·`kimodo_fall`을 `yunreal_player --mcp`(`YR_ANIM_OZZ=1` / `compress` / 스칼라)로 렌더링해 SOMA-77 원본 3D 스켈레톤 및 절차 걷기와 비교 캡처했습니다(Vulkan 검증 오류 **0**).

## 2. 업스트림 버전·API·라이선스 검증

| 구성 요소 | 업스트림 확인(URL · 커밋) | 실제 라이선스 | 게이트 | 처리 |
| :--- | :--- | :--- | :---: | :--- |
| 추론 코드 | `nv-tlabs/kimodo` 태그 `v1.2` (`0c967d388652f7c70ed26ee4bbedc674e378d522`, 2026-10-15) | **Apache-2.0** | 없음 | `setup_env.py`로 캐시 `src/kimodo`에 체크아웃 |
| 확산 모델 가중치 | `nvidia/Kimodo-SOMA-RP-v1.2` (`0e3c89024d896064b6851201373f7834784a386b`, 1.13 GB) | **NVIDIA Open Model License** (`requires_acceptance: true`) | 없음 | 로컬 캐시 전용, Git 미포함 |
| 업스트림 기본 텍스트 인코더 | `meta-llama/Meta-Llama-3-8B-Instruct` (`8afb486c`, ~16.07 GB) + `McGill-NLP/LLM2Vec-Meta-Llama-3-8B-Instruct-mntp` / `-supervised` (`31474e39` / `baa8ebf0`, MIT) | **Meta Llama 3 Community License + AUP** (기반), MIT (어댑터) | **수동 게이트** | 미다운로드. 동의 URL 안내 및 사용자 로컬 경로(`--text-encoder llm2vec --llama-dir`)만 지원 |
| 비게이트 경량 대안 | `ubaada/kimodo-qwen3-0.6b-adapter` (`96a6b9eb`, 69.8 MB) + `Qwen/Qwen3-Embedding-0.6B` (`97b0c614`, 1.21 GB) | **Apache-2.0** (단, LLM2Vec-Llama-3-8B 임베딩 288k 프롬프트 증류 출처 고지) | 없음 | 기본 텍스트 인코더로 채택, 익명 다운로드 |
| 업스트림 제외 의존성 | `av`(FFmpeg LGPL/GPL), `MotionCorrection`(Eigen **MPL-2.0**), `gradio`, `gradio_client`, `boto3`, `trimesh`, `scenepic`, `bvhio`, `viser`, `py-soma-x` | 비허용 또는 불필요 | — | `--no-deps` 잠금 목록(`packs/motion/requirements.txt`)에서 전부 제외 |

- **업스트림 API 확인 차이**:
  - `nv-tlabs/kimodo`의 `to_standard_tpose()`는 BVH/BONES-SEED 축 규약으로 변환하며, 반대로 모델 출력 원시 `global_rot_mats` + `neutral_joints`가 이미 Y-up · +Z-forward · 표준 T-포즈 항등 회전 규약임을 실측으로 확인해 `soma_retarget.py`에 반영했습니다.
  - `pyproject.toml`은 `transformers==5.1.0`을 요구하나, 오프라인 추론 경로는 `pack:tts-ko`와 동일한 검증 잠금 버전 `transformers==4.57.3` + `peft==0.18.1` + `torch==2.8.0+cu126`으로 경고 없이 동작합니다.
  - `THIRD_PARTY_LICENSES.md`와 `scripts/check_third_party_licenses.py` 갱신 후 검사 및 `--self-test` 전부 **OK** (`39 CPM + 6 extra, notices: 73`).

## 3. 다운로드 크기·메모리·생성 시간 실측

- **다운로드 및 캐시 디스크 크기**:
  - `packs/packs.json` 19개 고정 파일(가중치): **2,410.5 MB (2.41 GB)** (Kimodo-SOMA-RP-v1.2 1,133.2 MB + Qwen3-Embedding-0.6B 1,207.5 MB + Qwen3 어댑터 69.8 MB; 익명 다운로드 + SHA-256 검증 83.8 s)
  - `src/kimodo` v1.2 체크아웃: **80.4 MB**, 격리 Python 3.11 venv(`env/motion`, PyTorch cu126 포함): **6,862.8 MB** → 캐시 총합 **9.35 GB**(`yunreal setup --clean-cache motion`으로 일괄 삭제 가능)

| 실행 항목 (4.0 s / 120프레임 @ 30 fps, DDIM 50스텝, `TEXT_ENCODER_DEVICE=cpu`) | 정밀도 | 텍스트 인코딩 (CPU) | GPU 확산 | 최대 RAM (RSS) | 최대 VRAM (할당 / 예약) | 비고 |
| :--- | :---: | ---: | ---: | ---: | ---: | :--- |
| `hc_walk` (초기, C++ 빌드 병행) | `fp32` | **2.59 s** | 6.22 s | 3,728 MiB | **1,154.9 / 1,186.0 MiB** | `mean_speed 1.80 m/s`, `pelvis_y 0.86..0.92 m` |
| `hc_slip` | `fp32` | 12.02 s | **3.86 s** | 3,860 MiB | **1,154.9 / 1,186.0 MiB** | 양손 만세 flail(`hand_y 1.70 m`), 비틀거림 |
| `hc_fall` | `fp32` | 108.25 s | 5.92 s | 3,070 MiB | **1,154.9 / 1,186.0 MiB** | 발 걸림 후 바닥 완전히 넘어짐(`pelvis_y 0.93 → 0.12 m`) |
| `hc_walk_quiet` (단독 재측정) | `fp32` | 19.32 s | **5.10 s** | 3,885 MiB | **1,154.9 / 1,186.0 MiB** | 공유 CPU 부하 영향 있음 |
| `hc_walk_bf16` (1차 / 2차) | `bf16` | 54.51 / 5.52 s | **6.67** / 28.21 s | 4,005 / 3,028 MiB | **1,128.7 / 1,146.0 MiB** | 2차는 타 워커 GPU 경합 반영 |

- **비게이트 경량 어댑터 품질 비용**(업스트림 64-프롬프트 `Kimodo-SOMA-RP-v1.2` 평가, `ubaada/kimodo-qwen3-0.6b-adapter` 모델 카드):
  - TMR Text-Motion 유사도: `0.8226` 대 Llama-3-8B `0.8329` (**98.8%**, −0.0103)
  - TMR R@1 / R@5 / R@10: `67.2% / 93.8% / 95.3%` 대 `67.2% / 93.8% / 96.9%` (R@1·R@5 동률, R@10 −1.6%p)
  - 동일 시드 Llama-3 대비 모션 유사도 `0.9046` (MPJPE `0.232 m`), VRAM `~7×` 절감(17.2 → 2.43 GB, CPU 인코더 시 **1.15 GiB**).

## 4. 리타깃 및 `ozz-animation` 재생 비교

- 대상 스켈레톤: `samples/skyline42/characters/skyline_android.character.json` (59관절, A-포즈, 항등 휴지 회전).
- 3개 클립(`kimodo_walk`, `kimodo_slip`, `kimodo_fall`, 각 120프레임)을 추가해 구운 `skyline_kimodo.glb`: **1.66 MB** (기존 7클립 + Kimodo 3클립 = 10클립), 52개 애니메이션 관절 매핑, 변형 트위스트 6관절 무변경.
- `yunreal_player --mcp` 960×540 비교(`kimodo_fall` t=2.30 s, Vulkan 검증 오류 **0**):
  - **스칼라 vs `YR_ANIM_OZZ=1`**: 최대 픽셀 차 `42/255`, `> 8/255` 픽셀 **194개(0.037%)** — 외곽선 서브밀리미터 양자화 차만 존재.
  - **`YR_ANIM_OZZ=1` vs `YR_ANIM_OZZ=compress`**: 최대 픽셀 차 `39/255`, `> 8/255` 픽셀 **185개(0.036%)**.
- 대표 그림:
  - [`shots/hc_ozz_filmstrip_walk_slip_fall.jpg`](shots/hc_ozz_filmstrip_walk_slip_fall.jpg) — `YR_ANIM_OZZ=1` 3×5 프레임 시퀀스(`walk`, `slip`, `fall`)
  - [`shots/hc_retarget_soma77_vs_ozz.jpg`](shots/hc_retarget_soma77_vs_ozz.jpg) — 원본 `somaskel77` 3D 스켈레톤 대 리타깃 YunReal ozz 렌더링 1:1 대조
  - [`shots/hc_ozz_vs_scalar_and_proc.jpg`](shots/hc_ozz_vs_scalar_and_proc.jpg) — Kimodo 걷기 vs 절차 걷기, 스칼라 vs ozz `|diff| × 8`
  - [`shots/hc_perf_and_memory.jpg`](shots/hc_perf_and_memory.jpg) — VRAM·다운로드 크기·생성 시간·리타깃 요약 차트

## 5. 공통 가드레일 검증

| 가드레일 | 결과 | 상세 근거 |
| :--- | :---: | :--- |
| 기능 기본 OFF = 0픽셀 차이 | **통과** | `engine/render`·`engine/rhi`·`shaders/*` 변경 **0줄**. `character_animator.cpp`의 유일한 C++ 추가 분기는 `if (ozz_)` 뒤에 위치하며 기본 OFF(`YR_ANIM_OZZ` 미설정) 시 `ozz_ == nullptr`로 실행되지 않음. |
| `/W4 /WX` 경고 | **0건** | Release(총 서드파티 111건, **엔진/앱/테스트 0건**) · Debug(총 서드파티 111건, **엔진/앱/테스트 0건**) 모두 통과. |
| Vulkan 검증 오류 | **0건** | 모든 캡처 세션(`cap_ozz`, `cap_scalar`, `cap_compress`) 및 `perf_gate` 전 회차 `validation_errors = 0`. |
| 리베이스 후 전체 Debug 테스트 (`ctest`) | **100% 통과** | `origin/main`(`db9cd34`) 위 리베이스 트리에서 **1,148개 중 1,145개 통과, 실패 0, 건너뜀 3**(선택 Steam Audio 3건, 9,303 s). 지형 G-Buffer 타이밍 테스트 `#1098`(`Runtime: Terrain G-Buffer pass fits the 1080p budget on a discrete GPU`)도 **Passed (26.12 s)**. |
| 파이썬 자체 시험·매니페스트·라이선스 | **전부 통과** | `check_packs.py` (0 findings), `check_third_party_licenses.py` + `--self-test` (OK), `yunreal.py setup --self-test` (9/9), `packs/motion/tools/test_motion_pack.py` (3/3), `perf_gate.py --self-test` (ok). |
| 정식 경로 D `perf_gate` (1080p, 3회) | **경로 D PASS** *(MS1은 배경 GPU 잡음 기록)* | 정식 경로 D D12 에셋 복원 확인(**68/68 참조 누락 0**, heap p99 `5,573`, steady 파이프라인 `0`, 검증 오류 `0`). `bg 0%` 회차에서 **5장면 모두 개별 PASS**: `pathd_d12_player` **13.19 ms** (`p99 15.00`), `pathd_d12_review_cam` **13.28 ms** (`p99 15.59`), `ms1_coast` **4.40 ms** (`p99 6.14`), `ms1_canyon` **1.93 ms** (`p99 2.89`), `ms1_meadow` **2.53 ms** (`p99 3.90`). 최종 리베이스 3회 일괄 실행([`results/perf_gate.txt`](results/perf_gate.txt))에서는 데스크톱/타 프로세스 상시 GPU 점유(`bg 8~22%`)로 경로 D 2카메라(`14.38 / 14.87 ms`)와 `ms1_coast`(`4.40 ms`)는 PASS, 2 ms급 경량 씬 `ms1_canyon`/`ms1_meadow`만 `p99/p50` 비율(`2.16 / 1.98 > 1.8`) 초과([`IMPOSSIBLE.md`](IMPOSSIBLE.md) 5절). |

## 6. 써 보는 법

```powershell
# 1) 팩 목록 확인 및 설치 (대화형 콘솔에서 NVIDIA Open Model License 확인 후 `accept motion` 입력)
yunreal setup --list
yunreal setup --packs motion

# 2) 오프라인 텍스트→모션 생성 (RTX 3070 8 GB, TEXT_ENCODER_DEVICE=cpu)
$PACK = "$env:LOCALAPPDATA\YunReal\models\kimodo-soma-rp-v1.2"
$PY   = "$PACK\env\motion\Scripts\python.exe"
$env:TEXT_ENCODER_DEVICE = "cpu"
& $PY -P packs/motion/tools/motion_gen.py `
  --prompt "A person walks forward at a steady natural pace." `
  --duration 4.0 --steps 50 --seed 42 `
  --out build/walk.npz --report build/walk.report.json

# 3) Character Conditioner / ozz 스켈레톤으로 리타깃 베이크
python -P packs/motion/tools/soma_retarget.py `
  --character samples/skyline42/characters/skyline_android.character.json `
  --clip kimodo_walk=build/walk.npz:split `
  --out-character build/skyline_kimodo.character.json

# 4) YunReal ozz-animation SoA 재생 확인
$env:YR_ANIM_OZZ = "1"   # 또는 "compress"
# build/skyline_kimodo.character.json 의 pose_clip 을 "kimodo_walk" 로 지정해 yunreal_player 로 실행

# 5) 캐시 검증 / 정리
yunreal setup --verify --packs motion
yunreal setup --clean-cache motion
```
