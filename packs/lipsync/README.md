# pack:lipsync — Audio2Face-3D 오프라인 립싱크 베이크(항목 221·225)

WAV(예: `audio.tts` 결과)를 ARKit 52 블렌드셰이프 키프레임 클립(`*.yfacial.json`)으로 미리 굽는 도구입니다. 게임 실행 중에는 아무것도 돌지 않습니다. 런타임은 클립을 `facial.play`로 재생만 하므로 부하는 프레임당 약 0.02 ms입니다.

## 구성

| 항목 | 내용 |
| :--- | :--- |
| 모델 | `nvidia/Audio2Face-3D-v2.3-Mark`(회귀형 ONNX 76 MB + 데이터 약 245 MB), 리비전 `5451728` 고정 |
| 선택 모델(게이트) | `nvidia/Audio2Face-3D-v3.0`(2단계 확산, 725 MB, 리비전 `b741327`), `nvidia/Audio2Emotion-v2.2`(1.27 GB, 리비전 `ce13583`). `yunreal setup`은 받지 않습니다(아래 "v3.0"). |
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

## v3.0과 감정 자동 추정(항목 225, 게이트 저장소)

1. 본인 Hugging Face 계정으로 https://huggingface.co/nvidia/Audio2Face-3D-v3.0 (감정 추정까지 쓰면 https://huggingface.co/nvidia/Audio2Emotion-v2.2)에서 약관에 동의하고 `hf auth login`을 합니다.
2. 고정 리비전으로 로컬 캐시에 받습니다. 파일별 SHA-256은 `packs/packs.json`의 `x_gated_optional`에 있습니다.

```powershell
hf download nvidia/Audio2Face-3D-v3.0 --revision b74132732fd9a9d29b237bec193ded64c9745e91 --local-dir "$env:LOCALAPPDATA\YunReal\models\a2f3d_v3.0"
hf download nvidia/Audio2Emotion-v2.2 --revision ce1358310179ed7f6b6ea63fe4fa9de5694c1b87 --local-dir "$env:LOCALAPPDATA\YunReal\models\a2e_v2.2"
python packs/lipsync/tools/a2f_bake.py --model v3.0 --identity Mark --wav line.wav --out line.a2f.yfacial.json --emotion joy=0.6
```

- `--identity Claire|James|Mark`, `--seed`(확산 노이즈), `--emotion-auto`(Audio2Emotion 결과를 A2F 입력으로만 씀).
- Audio2Emotion 라이선스는 Audio2Face와 함께 쓰는 용도만 허용하고 감정 인식 용도를 금지합니다. 그래서 추정값을 폴백이나 게임 로직에 넘기지 않습니다.
- `mouthClose` 리타깃: NVIDIA 얼굴의 `mouthClose`는 립 간격을 거의 바꾸지 않지만 ARKit 규약(엔진 셰이프)에서는 `jawOpen`을 상쇄합니다. 그대로 옮기면 입술이 서로 뚫으므로, 원본 지오메트리의 립 간격을 재서 `mouthClose = jawOpen − 개구도`로 다시 정합니다(v2.3에도 적용, `--raw-mouth-close`로 끔).
- **v3.0 권장 옵션(항목 231, 기본 꺼짐)**: `--solve-rate network --mouth-close fit --gap-basis docs/experiments/phase_f25b/results/gap_basis.json`. 기본 리타깃은 중립 얼굴을 닫힘으로 보고 `jawOpen`만 계산해, v3.0의 입 벌림을 평균 2.6~3.6 mm 틀리게 옮깁니다. `fit`은 실제 립 틈을 우리 얼굴의 채널별 립 간격으로 맞춥니다. 기저는 절차 얼굴용이며, 다른 얼굴에는 채널별 립 간격 변화를 잰 JSON이 필요합니다. v3.0 신경망 자체가 양순음을 덜 닫는 점은 그대로입니다.
- `--lower-face-strength 1.2` 같은 값은 튜닝입니다(v3.0 공식값 1.0). 근거는 `docs/experiments/phase_f25b/LOG.md`에 있습니다.

## 측정값(F2-a, RTX 3070 Laptop 8 GB, Kokoro 문장 3개, 1.9~2.8 s)

| 경로 | 오디오 1초당 베이크 시간 | 추가 VRAM | 비고 |
| :--- | ---: | ---: | :--- |
| A2F DirectML | 433~458 ms(첫 실행 1669 ms, DML 컴파일 포함) | +666~673 MB | 추론 0.56~0.70 s + BVLS 풀이 0.53~0.59 s |
| A2F CPU | 768~873 ms | 0 | 추론 1.2~1.6 s |
| 폴백(음소→비짐, `facial.bake_lipsync`) | 8.8~11.5 ms | 0 | ML 없음, 정렬 12~20 ms |

F2.5 재측정(같은 문장, DML 셰이더 캐시가 데워진 상태): v2.3 312~405 ms / +666 MB, v3.0 505~632 ms / +1407 MB, 폴백 12~14 ms / 0 MB(오디오 1초당 시간 / 추가 VRAM). 품질 비교와 판정은 `docs/experiments/phase_f25/LOG.md`(v2.3·v3.0·폴백)와 `docs/experiments/phase_f2a/LOG.md`에 있습니다.

## 포함하지 않은 것

- 게이트 모델(v3.0, Audio2Emotion)은 `yunreal setup`이 받지 않습니다. 동의는 각자의 계정으로 해야 합니다. 감정은 `--emotion 이름=값`으로 직접 줄 수도 있습니다(A2F 명시 감정 10종: amazement, anger, cheekiness, disgust, fear, grief, joy, outofbreath, pain, sadness).
- 혀(tongue)·눈동자 출력은 쓰지 않습니다(`tongueOut`은 절차 셰이프에 없음).
