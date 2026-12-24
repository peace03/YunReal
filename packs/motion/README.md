# pack:motion — 텍스트→전신 모션 오프라인 팩 (`nv-tlabs/kimodo` v1.2, Phase H-c)

영어 텍스트 프롬프트에서 SOMA 77-관절(`somaskel77`) 3D 전신 모션을 오프라인으로 생성하고, YunReal Character Conditioner / `ozz-animation` 스켈레톤(`.glb` + `.character.json`)으로 리타깃해 굽는 선택 팩입니다. 게임 런타임에는 아무 ML 모델도 돌지 않으며, 구운 클립만 `ozz-animation` SoA(`YR_ANIM_OZZ=1` / `compress`)로 재생합니다.

## 구성과 라이선스

| 구성 요소 | 출처 / 리비전 | 라이선스 | 게이트 | 비고 |
| :--- | :--- | :--- | :---: | :--- |
| 추론 코드 | `nv-tlabs/kimodo` 태그 `v1.2` (`0c967d38`) | **Apache-2.0** | 없음 | `setup_env.py`가 로컬 캐시 `src/kimodo`에 체크아웃 |
| 확산 모델 가중치 | `nvidia/Kimodo-SOMA-RP-v1.2` (`0e3c8902`, 1.13 GB) | **NVIDIA Open Model License** | 없음 | 상업 이용·파생 허용, 출력물 소유권 주장 없음. 로컬 캐시 전용(Git 커밋 금지) |
| 공식 텍스트 인코더 어댑터 | `McGill-NLP/LLM2Vec-Meta-Llama-3-8B-Instruct-mntp` (`31474e39`) + `-mntp-supervised` (`baa8ebf0`) | **MIT** | 없음 | `yunreal setup`이 함께 받음 |
| 공식 텍스트 인코더 기반 | `meta-llama/Meta-Llama-3-8B-Instruct` (`8afb486c`, ~16.1 GB) | **Meta Llama 3 Community License + AUP** | **수동 게이트** | 소유자가 승인받은 뒤 `fetch_text_encoder.py`로 받음 |

- 총 다운로드(`yunreal setup --packs motion`): **1,478.0 MB(17개 파일)** + Python 3.11 venv(`env/motion`) + `nv-tlabs/kimodo` v1.2 소스. Llama 3 가중치는 별도입니다.
- 제외된 업스트림 선택 의존성: `av`(FFmpeg LGPL/GPL), `MotionCorrection`(Eigen MPL-2.0), `gradio`, `gradio_client`, `boto3`, `trimesh`, `scenepic`, `bvhio`, `viser`, `py-soma-x`.
- 남는 비-MIT/Apache/BSD 항목: PyTorch `cu126` 휠의 NVIDIA CUDA 런타임, `certifi`(MPL-2.0), `tqdm`(MPL-2.0 AND MIT), `typing-extensions`(PSF-2.0).
- **Built with Meta Llama 3**: Llama Materials나 파생물을 배포하면 이 문구·라이선스 사본·Notice가 필요합니다. 전체 의무는 `packs/packs.json`의 `base_model`과 `THIRD_PARTY_LICENSES.md`에 있습니다.

## 설치와 캐시 관리

```powershell
# 1) 목록 및 드라이런 확인
yunreal setup --list
yunreal setup --dry-run --packs motion

# 2) 설치 (대화형 콘솔에서 NVIDIA Open Model License 요지·URL 확인 후 `accept motion` 입력)
yunreal setup --packs motion

# 3) 무결성 검증 / 상태 확인
yunreal setup --status --packs motion
yunreal setup --verify --packs motion

# 4) 캐시 전체 삭제 (가중치 + nv-tlabs/kimodo 체크아웃 + Python venv 일괄 제거)
yunreal setup --clean-cache motion
```

## 공식 텍스트 인코더 받기

1. 본인 Hugging Face 계정으로 https://huggingface.co/meta-llama/Meta-Llama-3-8B-Instruct 에서 Meta 약관을 제출하고 승인을 기다립니다.
2. 이 PC에 그 계정으로 로그인되어 있어야 합니다(`hf auth login`은 소유자가 직접 실행).
3. 고정 커밋을 받습니다. 도구는 토큰을 읽거나 출력하지 않고, 접근이 없으면 해야 할 일을 안내하고 종료 코드 4로 끝납니다.

```powershell
$PACK = "$env:LOCALAPPDATA\YunReal\models\kimodo-soma-rp-v1.2"
$PY   = "$PACK\env\motion\Scripts\python.exe"
& $PY -P packs/motion/tools/fetch_text_encoder.py            # ~16.1 GB
& $PY -P packs/motion/tools/fetch_text_encoder.py --delete   # 임베딩을 캐시한 뒤 삭제해도 됩니다
```

## 오프라인 생성과 임베딩 캐시 (`TEXT_ENCODER_DEVICE=cpu`)

`motion_gen.py`는 항상 `HF_HUB_DISABLE_IMPLICIT_TOKEN=1`·`HF_HUB_OFFLINE=1`로 로컬 파일만 읽습니다.

```powershell
$env:TEXT_ENCODER_DEVICE = "cpu"
& $PY -P packs/motion/tools/motion_gen.py `
  --prompt "A person walks forward at a steady natural pace." `
  --duration 4.0 --steps 50 --seed 42 `
  --out build/hc_walk.npz --report build/hc_walk.report.json

# 프롬프트만 미리 캐시(확산·GPU 없이)
& $PY -P packs/motion/tools/motion_gen.py --prompt "A person trips and falls." --encode-only
```

- 프롬프트 임베딩은 `%LOCALAPPDATA%\YunReal\motion_embed_cache`(`YR_MOTION_EMBED_CACHE`/`--embed-cache`)에 `.npy` + `.json`으로 저장합니다. 키는 프롬프트, Llama·LLM2Vec·Kimodo 리비전, 정밀도·양자화입니다. `allow_pickle=False`로만 읽고 SHA-256이 다르면 버립니다. 저장소 안 경로는 거부합니다.
- 캐시된 프롬프트는 텍스트 인코더(와 Llama 가중치) 없이 동작합니다. `--no-embed-cache`로 끕니다. `yunreal setup --clean-cache all`이 캐시도 지웁니다.
- `--quant int8|nf4`는 `yunreal setup --packs motion --with-optional`(bitsandbytes 0.51.0, MIT)이 필요합니다. RTX 3070 노트북 PC 실측에서는 RAM도 시간도 줄지 않았고 임베딩만 달라지므로 기본값(`none`)을 권장합니다.
- RAM: 캐시에 없는 프롬프트는 피크 약 15.2 GB(커밋 22.7 GB)를 씁니다.

## SOMA 77-관절 → Character Conditioner / ozz 리타깃

```powershell
python -P packs/motion/tools/soma_retarget.py `
  --character samples/skyline42/characters/skyline_android.character.json `
  --clip kimodo_walk=build/hc_walk.npz:split `
  --clip kimodo_slip=build/hc_slip.npz:pelvis `
  --clip kimodo_fall=build/hc_fall.npz:pelvis `
  --out-character build/skyline_kimodo.character.json
```

- `somaskel77` 표준 T-포즈 회전 행렬을 Character Conditioner의 A-포즈(항등 휴지 회전) 스켈레톤 52개 애니메이션 관절(몸통·팔·다리·손가락 30개)로 리타깃하고, 변형 전용 트위스트 6관절(`*_twist_01_*`)은 엔진 `CharacterRig::apply_twist`에 맡깁니다.
- `YR_ANIM_OZZ=1` 또는 `YR_ANIM_OZZ=compress`로 `yunreal_player`를 띄우면 `pose_clip`을 포함한 모든 클립이 ozz-animation SoA 경로로 재생됩니다.

## 릴리스 게이트 (AI SBOM)

`packs/packs.json`의 모든 팩은 `code_license`, `weights_license`, `base_model`, `distilled_from`, `commercial_tier`를 선언합니다. `yunreal setup --verify`와 `yunreal_cli pak cook`은 `experimental_only`·미검증·누락 항목을 차단하며 우회 플래그는 없습니다. `soma_retarget.py`는 산출물 옆에 `<파일>.ai.json`(`{"ai_packs":["motion"]}`)을 써서 cook이 출처를 확인하게 합니다.
