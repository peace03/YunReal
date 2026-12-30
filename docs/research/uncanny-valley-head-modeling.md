# 불쾌한 골짜기 3D 머리 모델링 기법

- 상태: **실사 AAA 목표로는 실패 판정, 종료** (오너 결정 2026-12-30). 주력 실사 얼굴로 엔진에 넣지 않습니다.
- 도구: [`tools/uncanny_head/`](../../tools/uncanny_head/run.py) (Python + 헤드리스 Blender, 엔진과 무관한 오프라인 도구)
- 이 문서는 버전 16까지 이어진 얼굴 실험에서 남길 만한 방법만 정리한 것입니다.

## 1. 무엇인가

공개 통계 머리 모델(Google GNM Head v4)을 세 방향 사진에 맞춰 변형하고, 절차적으로 만든 피부·눈·화장·머리카락을 입히는 방법입니다. 이미지 텍스처를 쓰지 않습니다.

결과는 비율과 부품이 그럴듯하지만 **사람으로 보이지는 않습니다**. 가까이서 보면 피부가 지나치게 고르고, 머리카락이 가발처럼 무겁고, 시선이 비어 보입니다. 실사 얼굴로는 결함이지만, 그 어색함이 필요한 곳에는 쓸 수 있습니다.

| 쓸 만한 곳 | 쓰지 말 곳 |
|---|---|
| 공포물의 "사람 같은 것", 안드로이드, 인형·마네킹, 밀랍상, 가면, 멀리 보이는 석고상 | 실사 주인공·대화 클로즈업, 실존 인물 재현, 신원 식별 |

## 2. 단계

| 순서 | 스크립트 | 하는 일 |
|---|---|---|
| 1 | `gnm_head.py` | GNM에서 제어 메시(정점 12,466개)를 꺼냄. 평균 머리, 시드로 만든 가상의 머리, 피팅 결과 중 하나 |
| 2 | `landmarks.py` | MediaPipe 기준점 검출. 평균 머리 렌더 10장으로 각 점이 GNM 표면 어디인지 구함 |
| 3 | `normals_david.py`, `contour_snap.py` | 사진의 표면 법선 추정, 손으로 찍은 윤곽선을 사진의 경계에 붙임 |
| 4 | `gnm_multiview.py`, `gnm_mv_eval.py` | 세 사진의 카메라와 GNM 신원 계수를 함께 풂. 검출기 자체의 치우침을 렌더로 재서 뺀 뒤 한 번 더 풂 |
| 5 | `gnm_vertex_fit.py` | 모델의 형태 공간을 벗어나 **정점을 직접** 움직임. 윤곽선·법선·기준점에 맞추고 ARAP·이중 라플라시안·좌우 대칭으로 억제. 미분 렌더러 없이 희소 가우스-뉴턴 |
| 6 | `gnm_mend.py` | 피팅 중 찢어진 안와 정점을 주변에서 다시 채움 |
| 7 | `sculpt.py`, `normal_detail.py` | 두 번 세분, 안구 맞춤, 쌍꺼풀, 속눈썹·눈썹 가닥. 법선 지도의 잔 굴곡을 변위로 옮김(피팅한 경우만) |
| 8 | `untangle.py` | 서로 뚫거나 뒤집힌 면만 골라 풂. 나머지 정점은 그대로 둠 |
| 9 | `look.py`, `makeup.py`, `thickness.py` | 부위별 색·윤기 마스크, 솜털, 화장 레이어, 두께(빛 비침) |
| 10 | `hair_layers.py` | 두피와 머리 외곽선 사이를 채우는 가닥. 큰 타래, 중간 타래, 잔머리 세 층 |
| 11 | `expr_test.py`, `mesh_check.py` | 벌리기·미소·감기·오므리기에서 교차와 뒤집힘을 셈 |
| 12 | `render.py` | 클레이와 피부 렌더(`shading.py`, `shading_skin.py`, `corner.py`) |

`gpu_lock.py`는 공용 GPU 잠금(`%LOCALAPPDATA%\YunReal\gpu_exclusive.lock`)을 잡고 렌더합니다.

## 3. 준비

**프로그램**: Python 3.13(`numpy`, `scipy`, `pillow`, 피팅에는 `mediapipe`, `onnxruntime` 추가), Blender 5.2. Blender가 기본 폴더에 없으면 환경 변수 `BLENDER`로 알려 줍니다. 렌더는 OptiX GPU를 씁니다.

**`<face_source>` 폴더** (직접 받음, 커밋 금지):

| 경로 | 출처 | 언제 |
|---|---|---|
| `gnm/gnm_head.npz`, `gnm/head_sparse_68.txt` | [google/GNM](https://github.com/google/GNM), [google/gnm-v4](https://huggingface.co/google/gnm-v4) | 항상 |
| `mediapipe/face_landmarker.task` | [MediaPipe 모델](https://storage.googleapis.com/mediapipe-models/face_landmarker/face_landmarker/float16/1/face_landmarker.task) | 피팅 |
| `david/normal.onnx` | [DAViD ViT-L/16 384](https://facesyntheticspubwedata.z6.web.core.windows.net/iccv-2025/models/normal-model-vitl16_384.onnx) (1.4 GB) | 피팅 |

**입력 사진(피팅만)**: 왼쪽·정면·오른쪽 3장. 높이 500 px 안팎, 무표정, 밝은 회색 단색 배경, 어두운 머리. 기준 픽셀 거리가 이 크기에 맞춰져 있어 큰 사진은 먼저 줄입니다.

> **출처와 권리는 사용자가 확인해야 합니다.** 도구는 검사하지 않습니다. 동의 없는 실존 인물 사진은 쓰지 않습니다([로드맵 0절](../CHARACTER_ROADMAP.md)). 사진과 거기서 나온 모든 파일(메시, 기준점, 법선, 설정값, 렌더)은 이 공개 저장소에 넣지 않습니다.

## 4. 실행

```powershell
$T = "tools/uncanny_head"; $S = "<face_source>"; $W = "<저장소 밖 작업 폴더>"

# 사진 없이: 시드 7의 가상 머리
python $T/run.py $S $W $T/example.json head doll 7
python $T/run.py $S $W $T/example.json build doll
python $T/run.py $S $W $T/example.json check doll
python $T/run.py $S $W $T/example.json render doll

# 사진 3장에서: 설정은 example.json을 복사해 저장소 밖에 둠
python $T/run.py $S $W <내 설정.json> fit mine
python $T/run.py $S $W <내 설정.json> build mine fit

# 자체 시험용 입력(이 도구로 렌더한 가상 머리 3면과 설정)
python $T/synthetic_views.py $S <출력 폴더> 7
```

결과는 `<work>/<이름>_hair.npz`(메시, 눈, 치아, 가닥, 마스크)와 `<work>/f/`의 그림입니다.

### 설정 파일

`example.json`의 값은 특정 얼굴에 맞춘 것이 아닌 중립 예시입니다. `sculpt`·`detail`·`look`·`makeup`·`hair`·`multiview`·`fit` 절은 같은 역할의 스크립트에 그대로 전달되며, 가능한 항목은 각 스크립트 앞부분의 `P`에 있습니다. 머리 모양은 `hair.shell`(정면·측면 외곽선의 각도와 반지름)로 바꿉니다.

`views`의 항목(좌표는 모두 px, 형식 예시는 `synthetic_views.py`가 만드는 `config.json`):

| 항목 | 뜻 |
|---|---|
| `name`, `image` | 이름, 설정 파일 기준 상대 경로 |
| `side`, `ear_side` | 0 정면, 1 머리의 +x 쪽이 보임, -1 반대쪽. `ear_side`는 귀를 표시한 쪽 |
| `rows` | 측면 윤곽을 읽을 세로 범위 `[y0, y1]` |
| `ear` | 귀의 끝점 `top`, `low`, `back` (선택) |
| `lines` | 손으로 찍은 선. `profile`, `brow`, `jaw`, `ear`, `nostril`, `nostril2`. `p`의 점은 바깥이 진행 방향의 왼쪽에 오도록 나열, `r`은 찾을 폭 |
| `crops` | 법선 추정을 더할 확대 영역 `[x0, y0, x1, y1]` (선택, 첫 항목은 전체) |

## 5. 라이선스

| 항목 | 라이선스 | 주의 |
|---|---|---|
| `tools/uncanny_head/` 스크립트 | 이 저장소와 같음 | 모두 직접 작성 |
| GNM Head v4 코드·가중치 | Apache-2.0 | 결과 머리는 파생물이므로 배포할 때 라이선스 사본과 변경 표시가 필요. 학습 스캔의 피촬영자 동의 조건은 미확인 |
| DAViD 법선 모델 | MIT(코드·가중치) | 백본의 사전학습 자료는 미확인 |
| MediaPipe와 Face Landmarker | Apache-2.0 | 기준점 검출만 함 |
| onnxruntime / numpy·scipy / Pillow | MIT / BSD-3-Clause / MIT-CMU | 로컬 도구 |
| Blender | GPL | 외부 프로그램으로만 실행하고 엔진에 넣지 않음 |

비상업 조건의 FLAME/SMPL 계열, ArcFace 가중치, nvdiffrast는 쓰지 않습니다. 고지는 `THIRD_PARTY_LICENSES.md`에 있습니다. 법률 검토는 아닙니다.

## 6. 확인한 것과 하지 못한 것

2026-12-30, Windows 11, Python 3.13.15(numpy 2.6.0, scipy 1.18.1, pillow 13.0.0, mediapipe 1.5.0, onnxruntime 1.32.0), Blender 5.2.2 헤드리스.

| 항목 | 결과 |
|---|---|
| 평균 머리 `head` → `build` → `check` → `render` | **확인**. 끝까지 실행됨 |
| `synthetic_views.py`(시드 7) → `fit` → `build fit` → `check` → `render` | **확인**. 끝까지 실행됨. `fit`은 약 8분 30초 |
| 위 피팅 결과의 생김새 | 입력과 비슷한 얼굴이 나오지만, 입력에서 다문 입이 결과에서는 조금 벌어지고 눈꺼풀이 더 내려옴 |
| 정리한 스크립트를 **실제 사진**으로 실행 | **미확인**. 정리 전 스크립트는 단계별로만 돌렸고, 처음부터 끝까지 한 번에 돌린 적이 없음 |
| 시드 7 외의 가상 머리, 다른 머리 모양 설정 | **미확인** |
| 엔진 반입(리그, LOD, 가닥 변환, 셰이더 이식, 성능) | **미확인** |

메시 검사(서로 뚫는 삼각형 쌍 / 뒤집힌 삼각형, 전체 약 40만 면):

| 표정 | 평균 머리 | 합성 피팅 머리 |
|---|---|---|
| 무표정 | 864 / 5 | 127 / 0 |
| 입 벌리기 | 0 / 0 | 127 / 0 |
| 미소 | 0 / 0 | 127 / 2 |
| 눈 감기 → 보정 후 | 2448 / 8 → 2002 / 14 | 1662 / 7 → 1116 / 8 |
| 오므리기 → 보정 후 | 909 / 3 → 892 / 3 | 308 / 3 → 308 / 3 |

평균 머리의 무표정 교차는 대부분(765쌍) GNM 원본의 맞닿은 입술에서 생깁니다.

## 7. 알려진 한계

- **여전히 CG로 보입니다.** 모공 수준의 스캔 텍스처가 없고 피부·머리카락 색은 손으로 정한 재질값입니다. 실사 목표는 이 때문에 실패로 판정했습니다.
- **눈 감기 보정 형상에 교차와 뒤집힘이 남습니다.** 보정이 교차를 줄이지만 뒤집힌 면은 오히려 조금 늘 수 있습니다. 오므리기 보정은 거의 효과가 없습니다. 검사한 표정은 네 가지뿐입니다.
- **윤곽선은 사람이 찍어야 하고, 틀리면 그대로 망가집니다.** 턱선을 입과 목 위로 잘못 찍은 시험에서 입술이 찢어지고 턱이 불거졌는데도 스크립트는 오류 없이 끝났습니다. 피팅 뒤에는 반드시 `render`의 클레이 그림을 확인합니다.
- 세 사진이 서로 다른 얼굴이거나 표정·조명이 다르면(생성 이미지에서 흔함) 하나의 머리로 맞출 수 없습니다.
- 귀 안쪽, 콧구멍, 머리카락에 가린 부분은 사진에서 복원되지 않고 GNM 모양이 남습니다.
- 무거운 오프라인 결과물(머리카락 가닥 포함)이며 실시간용으로 줄이지 않았습니다.
