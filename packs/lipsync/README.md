# pack:lipsync — Audio2Face-3D 오프라인 립싱크 베이크(항목 221)

WAV(예: `audio.tts` 결과)를 ARKit 52 블렌드셰이프 키프레임 클립(`*.yfacial.json`)으로 미리 굽는 도구입니다. 게임 실행 중에는 아무것도 돌지 않습니다. 런타임은 클립을 `facial.play`로 재생만 하므로 부하는 프레임당 약 0.02 ms입니다.

## 구성

| 항목 | 내용 |
| :--- | :--- |
| 모델 | `nvidia/Audio2Face-3D-v2.3-Mark`(회귀형 ONNX 76 MB + 데이터 약 245 MB), 리비전 `5451728` 고정 |
| 라이선스 | 가중치는 NVIDIA Open Model License(MIT·Apache·BSD 아님). 로컬 캐시에만 두고 Git·배포 번들에 넣지 않습니다. 베이크 결과 클립만 게임 데이터입니다. |
| 캐시 위치 | `%YR_MODEL_CACHE%` 또는 `%LOCALAPPDATA%\YunReal\models\a2f3d_v2.3_mark` |
| 도구 | `tools/a2f_bake.py`(자체 구현. MIT SDK의 파이프라인을 읽고 다시 썼으며 SDK 코드는 복사하지 않음) |
| 매니페스트 | `packs/packs.json`의 `lipsync` 항목(파일 URL·SHA-256 고정, `requires_acceptance: true`) |

## 설치와 사용

1. 약관(https://www.nvidia.com/en-us/agreements/enterprise-software/nvidia-open-model-license/)을 읽고 동의합니다. Hub 저장소 자체는 게이트가 아니어서 로그인 없이 받을 수 있습니다.
2. `yunreal setup --packs lipsync`로 받습니다(약관 요지·URL을 보여 주고 대화형 동의를 받은 뒤 SHA-256을 확인해 캐시에 넣음). 확인만 할 때는 `yunreal setup --verify --packs lipsync`, 지울 때는 `yunreal setup --clean-cache lipsync`.
3. Python 3.11+ 환경에 `numpy scipy onnxruntime-directml`(또는 CPU만이면 `onnxruntime`)을 설치합니다.
4. 베이크합니다.

```powershell
python packs/lipsync/tools/a2f_bake.py --wav line.wav --out line.a2f.yfacial.json --emotion joy=0.6 --provider dml --report line.report.json
```

5. 엔진에서 재생합니다. `facial.play {"entity": "Speaker", "clip": "line.a2f.yfacial.json"}`

## 측정값(RTX 3070 Laptop 8 GB, Kokoro 문장 3개, 1.9~2.8 s)

| 경로 | 오디오 1초당 베이크 시간 | 추가 VRAM | 비고 |
| :--- | ---: | ---: | :--- |
| A2F DirectML | 433~458 ms(첫 실행 1669 ms, DML 컴파일 포함) | +666~673 MB | 추론 0.56~0.70 s + BVLS 풀이 0.53~0.59 s |
| A2F CPU | 768~873 ms | 0 | 추론 1.2~1.6 s |
| 폴백(음소→비짐, `facial.bake_lipsync`) | 8.8~11.5 ms | 0 | ML 없음, 정렬 12~20 ms |

품질 비교와 판정은 `docs/experiments/phase_f2a/LOG.md`에 있습니다.

## 포함하지 않은 것

- `nvidia/Audio2Emotion-v2.2`(오디오→감정 자동 추정)는 Hugging Face 게이트 저장소입니다. 로그인한 계정으로 https://huggingface.co/nvidia/Audio2Emotion-v2.2 에서 NVIDIA 약관에 동의해야 받을 수 있어서 우회하지 않고 제외했습니다. 감정은 `--emotion 이름=값`으로 직접 줍니다(A2F 명시 감정 10종: amazement, anger, cheekiness, disgust, fear, grief, joy, outofbreath, pain, sadness).
- 혀(tongue)·눈동자 출력은 쓰지 않습니다(`tongueOut`은 절차 셰이프에 없음).
