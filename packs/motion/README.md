# pack:motion — 텍스트→전신 모션 오프라인 팩 (`nv-tlabs/kimodo` v1.2, Phase H-c)

영어 텍스트 프롬프트에서 SOMA 77-관절(`somaskel77`) 3D 전신 모션을 오프라인으로 생성하고, YunReal Character Conditioner / `ozz-animation` 스켈레톤(`.glb` + `.character.json`)으로 리타깃해 굽는 선택 팩입니다. 게임 런타임에는 아무 ML 모델도 돌지 않으며, 구운 클립만 `ozz-animation` SoA(`YR_ANIM_OZZ=1` / `compress`)로 재생합니다.

## 구성과 라이선스

| 구성 요소 | 출처 / 리비전 | 라이선스 | 게이트 | 비고 |
| :--- | :--- | :--- | :---: | :--- |
| 추론 코드 | `nv-tlabs/kimodo` 태그 `v1.2` (`0c967d38`) | **Apache-2.0** | 없음 | `setup_env.py`가 로컬 캐시 `src/kimodo`에 체크아웃 |
| 확산 모델 가중치 | `nvidia/Kimodo-SOMA-RP-v1.2` (`0e3c8902`, 1.13 GB) | **NVIDIA Open Model License** | 없음 | 상업 이용·파생 허용, 출력물 소유권 주장 없음. 로컬 캐시 전용(Git 커밋 금지) |
| 기본(경량·비게이트) 텍스트 어댑터 | `ubaada/kimodo-qwen3-0.6b-adapter` (`96a6b9eb`, 69.8 MB) + `Qwen/Qwen3-Embedding-0.6B` (`97b0c614`, 1.21 GB) | **Apache-2.0** | 없음 | Llama-3 가중치 미포함(단, LLM2Vec-Llama-3-8B 임베딩에서 증류된 어댑터임 — 아래 참고) |
| 업스트림 기본 텍스트 인코더(선택·수동) | `meta-llama/Meta-Llama-3-8B-Instruct` (`8afb486c`, ~16.1 GB) + `McGill-NLP/LLM2Vec-*` (MIT) | **Meta Llama 3 Community License + AUP** | **수동 게이트** | `yunreal setup`이 절대 받지 않음. 동의 URL: https://huggingface.co/meta-llama/Meta-Llama-3-8B-Instruct |

- 총 다운로드 크기(`yunreal setup --packs motion`): **2,410.5 MB(19개 파일)** + Python 3.11 격리 venv(`env/motion`) + `nv-tlabs/kimodo` v1.2 소스.
- 제외된 업스트림 선택 의존성: `av`(FFmpeg LGPL/GPL), `MotionCorrection`(Eigen MPL-2.0), `gradio`, `gradio_client`, `boto3`, `trimesh`, `scenepic`, `bvhio`, `viser`, `py-soma-x`.
- 남는 비-MIT/Apache/BSD 항목: PyTorch `cu126` 휠의 NVIDIA CUDA 런타임, `certifi`(MPL-2.0), `tqdm`(MPL-2.0 AND MIT), `typing-extensions`(PSF-2.0).
- **증류 출처 고지**: `ubaada/kimodo-qwen3-0.6b-adapter`는 Apache-2.0으로 배포되며 Llama-3 가중치를 포함하지 않지만, 모델 카드에 따르면 `McGill-NLP/LLM2Vec-Meta-Llama-3-8B-Instruct-mntp`+`mntp-supervised` 임베딩을 288k 텍스트 프롬프트로 증류해 학습했습니다. 상업 배포 전 해당 증류 출처와 Meta Llama 3 약관 1.b.v의 적용 여부를 법무적으로 검토하십시오.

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

## 오프라인 생성 (`TEXT_ENCODER_DEVICE=cpu`)

`motion_gen.py`는 항상 `HF_HUB_DISABLE_IMPLICIT_TOKEN=1`과 `HF_HUB_OFFLINE=1`을 강제하며 로컬 캐시만 읽습니다.

```powershell
$PACK = "$env:LOCALAPPDATA\YunReal\models\kimodo-soma-rp-v1.2"
$PY   = "$PACK\env\motion\Scripts\python.exe"

$env:TEXT_ENCODER_DEVICE = "cpu"
& $PY -P packs/motion/tools/motion_gen.py `
  --prompt "A person walks forward at a steady natural pace." `
  --duration 3.5 --steps 50 --seed 42 `
  --out build/hc_walk.npz --report build/hc_walk.report.json
```

### 업스트림 Meta-Llama-3-8B 텍스트 인코더를 직접 쓰고 싶은 경우

1. 본인 Hugging Face 계정으로 https://huggingface.co/meta-llama/Meta-Llama-3-8B-Instruct 약관에 동의하고 로컬 폴더에 내려받습니다.
2. `McGill-NLP/LLM2Vec-Meta-Llama-3-8B-Instruct-mntp`와 `-mntp-supervised`도 로컬에 내려받습니다.
3. `--text-encoder llm2vec --llama-dir <경로> --mntp-dir <경로> --mntp-sup-dir <경로>`로 실행합니다(`TEXT_ENCODER_DEVICE=cpu` 권장).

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
