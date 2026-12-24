# Phase H-c 한계·미달·미검증 기록 (`IMPOSSIBLE.md`)

Phase H-c(`pack:motion`, `nv-tlabs/kimodo` v1.2) 구현과 검증 과정에서 실제로 부딪힌 제약, 게이트로 인해 실행하지 못한 경로, 품질·성능 손실을 수치와 함께 솔직하게 기록합니다.

## 1. 업스트림 기본 텍스트 인코더(`meta-llama/Meta-Llama-3-8B-Instruct`) 실추론 미검증

- **원인**: `nv-tlabs/kimodo` v1.2의 기본 텍스트 인코더(`LLM2VecEncoder`)는 `McGill-NLP/LLM2Vec-Meta-Llama-3-8B-Instruct-mntp` + `-mntp-supervised`(MIT, 비게이트) LoRA를 **수동 게이트 저장소**인 `meta-llama/Meta-Llama-3-8B-Instruct`(Meta Llama 3 Community License + AUP, 약 16.07 GB) 위에 얹어 실행합니다.
- **동의 URL**: <https://huggingface.co/meta-llama/Meta-Llama-3-8B-Instruct>
- **가드레일 준수**: 게이트 우회, 소유자 대신 약관 동의, 토큰 읽기/사용(`HF_HUB_DISABLE_IMPLICIT_TOKEN=1` 강제), 커뮤니티 재업로드/양자화 미러(`Aero-Ex/KIMODO-Meta3_llm2vec_*`, `matbee/kimodo-llm2vec-nf4`, `oneyoungmean/KIMODO-Meta3_llm2vec_INT8` 등) 사용을 **전부 금지**했습니다.
- **실제 미검증 범위**:
  - `packs/motion/tools/motion_gen.py`에 `--text-encoder llm2vec --llama-dir ...` 오프라인 로딩 경로는 구현하고, 로컬 파일이 없을 때 동의 URL을 안내하며 안전하게 중단하는 단위 시험은 통과했으나, **실제 Meta-Llama-3-8B 가중치로 추론·VRAM·품질 비교는 실행하지 못했습니다**.
- **채택한 대안과 품질 비용**:
  - 비게이트 Apache-2.0 경량 어댑터 `ubaada/kimodo-qwen3-0.6b-adapter` (`96a6b9eb`, 69.8 MB) + `Qwen/Qwen3-Embedding-0.6B` (`97b0c614`, 1.21 GB)를 기본 텍스트 인코더로 채택했습니다.
  - 업스트림 모델 카드의 64개 보류 프롬프트(Kimodo 데모 18 + HumanML3D 46, 고정 `Kimodo-SOMA-RP-v1.2`, `bf16` 인코더 + `fp32` 확산) 비교 수치:
    - **TMR Text-Motion 유사도**: `0.8226` 대 Llama-3 `0.8329` (**−0.0103**, 공식 대비 **98.8%**)
    - **TMR 검색 정확도 R@1 / R@5 / R@10**: `67.2% / 93.8% / 95.3%` 대 `67.2% / 93.8% / 96.9%` (R@1·R@5 동률, R@10 **−1.6%p**)
    - **동일 시드 Llama-3 대비 모션 유사도**: TMR 공간 `0.9046`, 3D 관절 평균 거리 **MPJPE `0.232 m`**
    - **자원 절감**: 다운로드 `~1.28 GB` 대 `~16.4 GB`, 전체 GPU VRAM `~2.43 GB` 대 `~17.2 GB` (`TEXT_ENCODER_DEVICE=cpu` 적용 시 본 측정 **1.15 GiB**)
  - **증류 출처 법무 유의점**: `ubaada/kimodo-qwen3-0.6b-adapter`는 Apache-2.0으로 배포되며 Llama-3 가중치를 전혀 포함하지 않지만, 모델 카드에 따르면 `LLM2Vec-Meta-Llama-3-8B-Instruct` 임베딩을 288k 프롬프트로 증류해 학습했습니다. 상업 배포 시 Meta Llama 3 Community License 1.b.v(출력물로 타 LLM 개선 제한) 해당 여부를 별도 법무 검토해야 합니다.

## 2. 업스트림 선택 의존성 제외와 발 미끄러짐 후처리

- `nv-tlabs/kimodo` `pyproject.toml`의 `av>=16.1.0`은 LGPL/GPL FFmpeg 바이너리를 포함하고, `MotionCorrection` C++ 발 미끄러짐 후처리 확장은 `Eigen 3.4.0`(**MPL-2.0**)을 가져옵니다.
- 허용 라이선스 가드레일에 따라 `av`, `MotionCorrection`, `gradio`, `gradio_client`, `boto3`, `trimesh`, `scenepic`, `bvhio`, `viser`, `py-soma-x`를 모두 설치 목록에서 제외했습니다.
- 결과: Kimodo v1.2의 `post_processing=False` 원시 출력을 그대로 리타깃합니다(v1.2 자체가 v1.1 대비 발 미끄러짐을 개선했고, YunReal 런타임은 자체 Two-Bone / FABRIK 발 IK를 제공합니다). Python venv에 남는 비-MIT/Apache/BSD 구성은 PyTorch `cu126` 휠의 NVIDIA CUDA 런타임, `certifi`(MPL-2.0), `tqdm`(MPL-2.0 AND MIT), `typing-extensions`(PSF-2.0), NumPy/SciPy 휠의 GCC 런타임(`GPL-3.0 WITH GCC-exception`)입니다.

## 3. 공유 워크스테이션(CPU/GPU 경합)에 의한 CPU 텍스트 인코딩·로드 시간 편차

- RTX 3070 Laptop 8 GB 환경에서 다른 Phase H 워커 2개와 CPU·GPU를 공유하므로, `TEXT_ENCODER_DEVICE=cpu`의 CPU 로드·인코딩 시간 편차가 큽니다:
  - CPU가 비교적 한산할 때: 텍스트 인코딩 **2.59 s**, `fp32` 확산(50스텝, 120프레임) **3.86~5.10 s**
  - 병렬 C++ 컴파일/메시 임포트와 겹칠 때: 텍스트 인코딩 **19.3~108.3 s**, `text_encoder_load` **42~298 s**, `bf16` 확산도 GPU 경합 시 `6.67 s` → `28.21 s`로 지연됨
- `bf16` 모드 피크 VRAM: `motion_gen.py`가 체크포인트를 CUDA에 `fp32`로 올린 뒤 트랜스포머 서브모듈만 `bf16`으로 캐스팅하므로 피크 VRAM이 `1,128.7 MiB`(`fp32` `1,154.9 MiB`와 거의 동일)로 기록되었습니다. 체크포인트를 CPU에서 먼저 `bf16`으로 변환해 올리면 약 ~600 MiB 수준까지 더 줄일 수 있습니다.

## 4. `somaskel77` → `skyline_android` 리타깃과 `ozz-animation` 양자화 한계

- `somaskel77`(77관절) 중 얼굴·말단 25관절(`Jaw`, `LeftEye`, `RightEye`, `HeadEnd`, 손가락 메타카르팔 `Index1`~`Pinky1`, 손가락·발가락 끝점 `*End`, `Neck1`은 `Neck2` 전역 회전에 합산)은 `skyline_android`(59관절)에 1:1 대응이 없어 52개 애니메이션 관절로 매핑하고 6개 트위스트 관절은 `CharacterRig::apply_twist`에 맡깁니다.
- `YR_ANIM_OZZ=1` / `compress` 재생은 ozz 런타임의 15비트 쿼터니언 양자화로 인해 스칼라 `CharacterRig` 대비 외곽선 수준 픽셀 차이(`kimodo_fall` t=2.30 s, 960×540 기준 `> 8/255` 픽셀 **194개 = 0.037%**, 최대 차 42/255)가 발생합니다(Phase E2 `IMPOSSIBLE.md` 1절과 동일한 원리적 한계).
- `fall`처럼 캐릭터가 바닥에 완전히 눕는 클립은 `CharacterAnimator::update`의 `pose_clip` 모드에서 `Root.x/z`를 0으로 고정하므로, 미끄러짐·넘어짐 수평 이동을 화면에 보여 주려면 `soma_retarget.py`의 `:pelvis` 모드로 `pelvis`에 수평 오프셋을 실어야 합니다. 일반 이동(`walk`)은 `:split` 모드로 `Root`에 수평 이동을 분리합니다.

## 5. 공유 GPU 환경의 `perf_gate` 3회 일괄 실행 `p99/p50` 잡음

- 정식 경로 D D12 에셋(68/68 참조 누락 0, `heap_allocs_p99 = 5,573`, `pipelines_steady = 0`, `validation_errors = 0`)에서 `pathd_d12_player`(13.19~14.38 ms)와 `pathd_d12_review_cam`(13.28~14.87 ms)은 모든 회차에서 `15.0 ms` 예산을 통과했습니다.
- `bg 0%` 회차 기준으로는 MS1 3종도 모두 개별 통과(`coast 4.40 ms / ratio 1.61`, `canyon 1.93 ms / ratio 1.50`, `meadow 2.53 ms / ratio 1.54`)했으나, 리베이스 후 3회 연속 일괄 실행(`results/perf_gate.txt`) 도중 호스트 GPU에 상시 8~22% 배경 부하(`bg 8~22%`)가 유지되면서 2 ms급 경량 씬(`ms1_canyon` p50 1.93 ms, `ms1_meadow` p50 2.52 ms)에 ~1.5 ms 지터가 얹혀 `p99/p50` 비율(`2.16`, `1.98 > 1.8`)만 초과했습니다. Phase H-c는 `engine/render`·`engine/rhi`·셰이더를 단 한 줄도 수정하지 않았습니다.

