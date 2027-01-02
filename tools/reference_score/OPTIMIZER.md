# Reference Score 수치 최적화기

Python 3.10 이상에서 [기본 채점 패키지](README.md)를 설치하고 저장소 루트에서 실행한다. YunReal 헤드리스 MCP 한 세션에서 장면을 편집·캡처하고 기존 `score.py`가 사용하는 부위별 IoU와 ΔE 환산 점수로 비교한다.

```powershell
. .\scripts\vulkan_env.ps1
python -X utf8 -B scripts/ref_score_optimize.py config.json --out qa/gates/reference-score/opt-run --patience 5
```

아래 예시에서 파일 경로는 설정 파일 기준이다. 레퍼런스는 [부위 JSON](README.md) 두 개로 준비한다. 카메라 기준은 `clay`와 비교하는 형상 마스크이며 각 부위에 `part`와 `other`가 필요하다. 조명·재질 기준은 `lit`의 샘플링 부위로 형상·색을 함께 보거나 색만 볼 수 있다. 두 기준 해상도와 카메라를 맞춘다. 캐릭터 C단계에는 검증된 클레이 레퍼런스를 사용한다.

```json
{
  "scene": "study.yun.scene.json",
  "camera": "main_camera",
  "camera_reference": "camera-areas.json",
  "reference": "look-areas.json",
  "camera_goal": 98,
  "look_goal": 99.5,
  "frames": 1,
  "parameters": [
    {"name":"pan","entity":"main_camera","field":"camera_x","min":-0.8,"max":0.8,"step":0.2,"resolution":0.005},
    {"name":"zoom","entity":"main_camera","field":"fov_deg","min":35,"max":65,"step":5,"resolution":0.05},
    {"name":"sun","entity":"sun_main","field":"light_lux","min":40000,"max":120000,"step":10000,"resolution":100},
    {"name":"gloss","entity":"specimen","field":"roughness","min":0.1,"max":0.9,"step":0.1,"resolution":0.005}
  ]
}
```

- 지원 필드 `camera_x/y/z`, `fov_deg`, `ortho_height_m`, `light_lux`, `light_pitch`, `light_yaw`, `base_r/g/b`, `roughness`. 카메라 위치는 m, 광량은 lux, 각도는 도, 색은 선형 재질 값이다. 재질은 `MeshRenderer.material`의 `.yun.mat.json`을 대상으로 한다. 장면 초기값은 지정된 탐색 범위 안에 있어야 한다.
- 카메라는 부위별 형상 목표와 이미지 정렬 검사를 통과하면 고정한다. 조명·재질은 부위별 점수의 평균이 개선된 후보를 유지하고 모든 부위가 목표에 도달하면 종료한다. 전체 좌표를 한 번씩 탐색하는 라운드에서 개선이 없으면 탐색 간격을 줄인다. 회귀 후보를 캡처한 뒤에는 같은 MCP 세션의 최고점 값으로 즉시 돌아간다.
- `optimization.json`의 `parameters`와 `patch`는 최고점 상태이며 `materials/`에는 해당 패치가 참조하는 재질 사본이 있다. 기존 장면과 재질 파일은 그대로 두고, 최고점 상태를 재현하려면 같은 원본을 연 세션에 `patch`를 적용한다. 카메라·조명 상태가 프레임마다 바뀌는 장면은 고정 캡처 조건으로 구성한다.
- 종료 코드 `0`은 수치 목표 통과, `1`은 평가 예산 소진, `2`는 실행 또는 Vulkan 검증 실패, `3`은 정체다. 정체 시 `next_action`, `needs_structural_edit`, `unresolved_parts`를 작업자에게 넘긴다. 사진만으로 물리 파라미터의 유일성을 증명할 수 없으므로 복수 후보가 비슷한 점수를 받을 수 있다.

합성 소품 재현·재질 불일치 정체·100회 벤치마크를 한 번에 실행하려면 GPU 잠금을 확보한 세션에서 다음 명령을 사용한다. 벤치마크는 기준 1회와 탐색 99회를 실제 512×288 렌더로 채점하며, 카메라 통과 후 조명·재질 목표에 도달해도 100회를 채운다. 전체 실행 시간에는 플레이어 초기화와 종료가 포함된다.

```powershell
python -X utf8 -B scripts/ref_score_benchmark.py --out "$env:LOCALAPPDATA/YunReal/reference_score/phase2/new-run"
```

`benchmark-summary.json`에 점수·파라미터 오차·소요 시간·검증 오류를 남기며 각 실행 폴더에서 `comparison.png`와 `score-curve.png`를 확인한다.
