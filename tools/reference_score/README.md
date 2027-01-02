# 레퍼런스 이미지 채점과 YunReal 캡처

Windows Python 3.10 이상에서 외부 가상 환경을 만들고, 저장소 루트에서 필요한 패키지를 설치한다. 모델 없이 캐릭터, 소품, 배경, 룩데브를 같은 방식으로 비교할 수 있다. [원본 및 변경 내역](SOURCE.md).

카메라·조명·재질의 연속 값을 자동으로 맞추려면 [Phase 2 수치 최적화기](OPTIMIZER.md)를 사용한다.

## 캐릭터 C단계 얼굴 측정

[로드맵](../../docs/REFERENCE_SCORE_ROADMAP.md)의 캐릭터 기준은 `refscore.face`에서 계산한다. 아래 캡처 래퍼의 `score.py` 결과는 C단계 보조 지표로 사용한다.

1. 참조 좌표와 얼굴 영역을 저장하고 `file_digest`로 최초 해시를 기록한다. 이후 입력을 `read_locked`로 읽는다.
2. 출발 메시에서 판독한 픽셀을 `bind_surface`에 넣어 보이는 삼각형과 내부 좌표를 구한다. 눈의 기하학적 표시점처럼 메시에서 명시한 정점도 쓸 수 있다. 토폴로지와 대응점은 반복 전체에서 고정한다.
3. 캘리브레이션이 끝난 3×4 핀홀 카메라를 고정한다. 수정 메시의 `surface_points`를 `project`로 투영하고, 같은 픽셀 격자에서 `errors`로 RMS·최댓값·1mm 판정을 구한다. `alignment`는 사전에 고른 얼굴 내부 점으로 배율·평행이동을 진단한다.
4. 두 시점 이상에서 동일한 기하학적 특징이어야 `triangulate`의 재투영 잔차를 해석할 수 있다. 고정 카메라 두 시점에 대한 `epipolar_bound`가 합격선을 넘으면 해당 좌표 쌍을 한 3D 점으로 설명할 수 없다. 시점마다 다른 표면점을 드러내는 실루엣은 별도로 평가한다.

## 영상 채점 및 캡처

```powershell
python -m pip install -r tools/reference_score/requirements.txt
python -X utf8 -B scripts/ref_score_capture.py --reference ref.png --self-check
. .\scripts\vulkan_env.ps1
python -X utf8 -B scripts/ref_score_capture.py --reference ref.png --scene stage.yun.scene.json --aov clay --file stage.yun.scene.json
```

기본 플레이어는 `build/windows-msvc-release/apps/yunreal_player/yunreal_player.exe`다. 다른 빌드는 `--exe`로 지정한다. 장면의 주 카메라를 사용한다. 표준 캡처는 `lit`이며 형상 단계에는 `clay`를 사용한다. 기존 캡처는 `--image`로 넘긴다. 래퍼는 창 없이 플레이어를 실행하며 Vulkan 검증 레이어 활성화와 오류 수를 기록한다.

기본 출력은 `qa/gates/reference-score/gate.json`이다. 단계나 레퍼런스가 다르면 별도 `--out`을 지정하고 출력은 로컬에 보관한다. 종료 코드 0은 수치 게이트 통과, 1은 카메라 또는 점수 미달, 2는 실행 실패다. `score/index.html`과 캡처는 나란히 비교할 때 사용한다.

- 카메라 검사에서 `camera.off`가 참이면 부위 점수와 최고점 기록을 갱신하지 않는다. 이동은 레퍼런스에 대한 x/y 픽셀, 배율은 이미지 중심 기준이다. 원본 검출 기준은 위치가 긴 변의 0.4% 초과 또는 배율 차이가 1% 초과이며 정렬 후 색 오차가 5% 넘게 개선될 때다. 회전과 원근, 실제 카메라 좌표나 mm 단위 오차는 나란히 비교하거나 별도로 측정한다.
- `parts`에는 형상 IoU × 100, CIE Lab ΔE 기반 색 유사도 점수(0~100), 좌·우·상·하 가장자리 편차(px)를 남긴다. 색 점수는 `max(100 − 4 × 평균 ΔE, 0)`이며 큰 값이 좋다. 자동 영역은 참조 이미지의 색과 위치로 분리한다. 일관된 부위 측정은 아래처럼 `--reference areas.json`을 사용한다. 부위 색과 제외할 색을 지정하면 IoU를 계산한다. 평탄한 자동 배경이나 형상을 정의하지 않은 영역에서 계산할 수 없는 값은 `null`이다.
- 90점 수치 게이트와 최고점 판정은 각각 기록한다. 원본은 전체가 1점 이상 또는 명시한 부위가 5점 이상 하락하면 회귀 불합격으로 판정한다. 초기 기준부터 `--file`로 변경 파일을 모두 넘기면 회귀 시 복원하고 거절본을 `score/undone/`에 보존한다. `--manual-back`으로 복원 시점을 선택할 수 있다. 이 경우 `gate.json`의 `rollback_argv`에 실행 인자가 남는다.

```powershell
python -X utf8 -B scripts/ref_score_capture.py --back --file stage.yun.scene.json
```

```json
{"ref":"ref.png","pass":90,"areas":[{"name":"손잡이","points":[[20,20],[150,20],[150,140],[20,140]],"part":["#c02020"],"other":["#eeeeee"],"blur":6}]}
```

선택 기능 `--depth`의 Python 의존성은 `python -m pip install -r tools/reference_score/requirements-depth.txt`로 설치한다. 기본값은 고정 리비전 `5426e4f0f36572d16453bbda7a8389317b1bef99`의 **Depth Anything V2 Small** (Apache-2.0)이다. 사전에 보유한 Hugging Face 로컬 캐시의 설정과 safetensors가 필요하다. Base/Large/Giant 가중치는 CC BY-NC 4.0이다. 이 기능은 전체 이미지의 상대 깊이 차이를 표시하며 채점에는 영향을 주지 않는다. [공식 크기별 라이선스](https://github.com/DepthAnything/Depth-Anything-V2#license) · [Small 모델 카드](https://huggingface.co/depth-anything/Depth-Anything-V2-Small-hf).
