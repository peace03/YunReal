# Phase H-c 한계·미달·미검증 기록 (`IMPOSSIBLE.md`)

Phase H-c(`pack:motion`, `nv-tlabs/kimodo` v1.2) 구현과 검증 과정에서 실제로 부딪힌 제약, 게이트로 인해 실행하지 못한 경로, 품질·성능 손실을 수치와 함께 솔직하게 기록합니다.

## 1. 공식 텍스트 인코더 실추론 (H-c 시점 미검증, H-c2에서 해소)

H-c 시점에는 `meta-llama/Meta-Llama-3-8B-Instruct`가 게이트라 실행하지 못했고 임시 대체 인코더를 썼습니다. Phase H-c2에서 공식 텍스트 인코더로 교체했습니다([`../phase_h_c2/LOG.md`](../phase_h_c2/LOG.md)). 임시 인코더와 그 캐시는 삭제했습니다.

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

