# 옵션 1 형상 위 3면도 역렌더링

**상태 — 실제 입력·렌더 검증 전.** 기준은 [옵션 1](../opt1/LOG.md)의 `f261f423`이다. [옵션 2](../mv_opt2/LOG.md)의 PyTorch 래스터러와 [공용 표면 작업](../mv_surface/LOG.md)의 피부·가닥 도구를 사용한다. 실행 준비 중 다른 작업이 GPU 잠금을 먼저 획득해 입력 피팅, CMake 타깃 빌드, GPU 검증을 보류했다.

## 재질 추정

- 원래 GNM 정합 형상을 고정한다. 가려진 면을 깊이로 걸러 각 뷰의 관측을 UV에 대응시킨다. MediaPipe의 기존 얼굴 기준점과 피부·옷 분류를 쓰며, 이번 단계에는 DAViD 법선 추론이 필요 없다.
- 세 뷰에서 멜라닌·혈액·거칠기·정반사율을 하나로 공유한다. 뷰마다 주광 방향, 넓은 보조광 비율, 노출을 따로 피팅한다. 중성 배경으로 채널 균형을 잡고 흰 셔츠의 확산 반사율 0.80을 노출 기준으로 둔다. 눈, 눈썹, 입술, 윤곽 부근, 포화 픽셀은 피부색 추정에서 제외한다. 어두운 방향의 큰 잔차에는 낮은 가중치를 주어 그림자가 색소로 굳어지는 영향을 줄인다.
- 거칠기 초기값 세 곳에서 시작하고 UV 블록을 나눠 훈련에서 제외한 블록의 오차로 고른다. 기존 색소와 기준 거칠기·정반사율을 고정하고 조명만 다시 맞춘 비교값도 구한다. 셔츠 반사율 가정을 0.70과 0.90으로 바꾼 결과를 로컬 보고서에 함께 쓴다.
- 출력은 미지의 조명과 카메라 처리를 가정한 영상 기반 추정이다. 셔츠 기준에도 음영과 이미지 생성기의 색 보정이 섞일 수 있다. 산소화는 0.80으로 고정했다. 광원 크기와 거칠기, 광량과 정반사율은 서로 대체될 수 있다. 피팅한 GGX 거칠기와 반사율을 실시간 셰이더의 미세 법선 배율과 반사 세기로 옮기는 단계에는 근사가 들어간다. 초기값 및 셔츠 기준을 바꾼 결과는 불확실성의 일부만 보여 준다.

## 결함 분석과 수정

| 현상 | 관찰과 변경 |
|---|---|
| 측면이 덜 돌아감 | 이전 `views.py`는 45°에서만 정면 기준 궤도를 만들었고, 측면에서는 랜드마크로 추정한 자세를 그대로 사용했다. 저장된 측면 카메라의 정면 대비 회전량은 62.25°였다. 입력 뷰의 좌우 방향만 채택하고, 시트의 전후 두 열 모두 정면 카메라에서 90° 회전시킨다. 자유 카메라의 추정에는 3면도 사이의 얼굴 불일치, 가려진 기준점, 초점거리와 얼굴 깊이의 결합이 영향을 줄 수 있다. 형상을 고정하고 90°를 강제한 재투영 오차는 아직 비교하지 않았다. 기존 카메라는 피부 UV 샘플링에 사용한다. |
| 눈 밑 어두운 얼룩 | 이전 도구는 조명 분리 뒤 남은 공간 변화도 색소 지도에 넣었다. 눈 밑의 넓은 멜라닌 상승을 완화하고, 작은 점과 고주파는 남긴다. 실제 얼룩이 형상 음영에도 있는지 재질 패스로 확인이 필요하다. |
| 관자놀이 회색 얼룩 | 여섯 방향의 헤어 투과 텍스처가 2 mm 격자에서 생성되고, 실내광 채널이 피부 반사에도 곱해진다. 관자놀이 영역에서 이웃보다 국소적으로 어두운 투과값을 완화한다. 넓은 머리 그림자는 유지하도록 마스크와 보정 폭을 제한했다. 얼룩의 지배적인 원인은 아직 렌더로 분리하지 않았다. |
| 가르마 사이 두피 틈 | 기존 안내선이 먼 자리만 골라 가르마 양쪽의 두피에 안내선을 옮겨 심는다. 같은 쪽 안내선의 흐름을 따라가며 시작 부분의 가닥 퍼짐을 줄인다. 새 가닥의 투과량은 이웃 안내선 값을 재사용했다. |
| 속눈썹 밀도·곡률 | 기존 가닥 표에서 큰 간격을 찾고 눈꺼풀 UV 위에 가닥을 보충한다. 가닥 방향과 곡률을 새 뿌리의 기저로 옮기며, 윗속눈썹의 좌우 흔들림을 줄인다. 인물 포맷의 속눈썹 연속 구간과 긴 머리카락의 시작 인덱스를 함께 맞춘다. |
| 옆머리에 가려진 귀 | 기존 형상에는 귀 뒤로 넘긴 다발이 없어, 실제 90° 시트에서 가르마 보정 효과와 함께 확인한 뒤 손볼 부분이다. |

## 로컬 실행

`$inputSheet`, `$models`, `$nobody`에는 각각 로컬 3면도, 기존 MediaPipe 모델 폴더, 라이선스 문서에 기록한 MIT 원작 체크아웃을 지정한다. `$cuts`는 저장된 등록 영상 너비와 일치하도록 원본에서 세 패널을 자르는 경계다. 기존 GNM 풀과 인물, 정합 형상, 헤어 안내선은 `opt1\keep`에서 읽고 기존 MV 옵션 2의 UV 배치 파일을 재사용한다.

```powershell
$base = Join-Path $env:LOCALAPPDATA 'YunReal'
$old = Join-Path $base 'opt1/keep'
$out = Join-Path $base 'opt1_inv'
$work = Join-Path $out 'work'
$uv = Join-Path $base 'mv_opt2/keep/uv_r9.npz'
New-Item -ItemType Directory -Force $work, "$out/keep", "$out/sheet" | Out-Null
python -I tools/trellis_head/panels.py split $inputSheet $cuts "$work/input"
python -I tools/mv_recon/view_inputs.py skin "$work/input/views.json" $models "$work/masks"
python -I tools/trellis_head/inverse_skin.py $old "$work/input/views.json" "$work/masks" $nobody "$work/fit.npz" "$out/keep/fit-report.json"
python -I tools/trellis_head/inverse_finish.py $old "$work/fit.npz" "$out/keep/portrait.yhuman"
python -I tools/trellis_head/views.py "$old/refined.npz" $uv "$work/masks" right "$work/views.json" "$work/squares.json" --profile-90

$cli = 'build/windows-msvc-release/apps/yunreal_cli/yunreal_cli.exe'
& $cli portrait-review --views "$work/views.json" --out "$work/before" --pool "$old/pool.yhpool" --person "$old/h2.yhuman" --hair --measure 150
& $cli portrait-review --views "$work/views.json" --out "$out/keep/render" --pool "$old/pool.yhpool" --person "$out/keep/portrait.yhuman" --hair --measure 150
python -I tools/trellis_head/sheet.py compare "$work/squares.json" "$work/input/views.json" "$work/before" "$out/keep/render" _soft "$out/sheet/softlight.png"
python -I tools/trellis_head/sheet.py compare "$work/squares.json" "$work/input/views.json" "$work/before" "$out/keep/render" - "$out/sheet/studio.png"
```

입력·크롭·마스크·시트·가중치·피팅 결과와 입력에 대한 수치는 로컬에 둔다. 검증 후 작업 폴더와 임시 환경·가중치·캡처를 정리하고 최종 시트와 렌더를 로컬 산출물 위치에 남긴다.

## 자가 개선 기록과 남은 검증

- 같은 측면 행에서 입력과 두 렌더의 각도 의미가 달라지던 문제를 분리했다. 피팅용 카메라는 예전 UV 대응을 쓰고, 비교 렌더에는 같은 90° 카메라와 조명을 두 인물 모두에 적용한다.
- 얼룩은 색소와 헤어 투과에서 각각 국소 보정한다. 렌더를 실제로 열어 그림자와 색소를 구분하고, 접사에서 눈꺼풀·가르마·머릿결·귀를 재검토한다.
- Python 구문 검사와 가벼운 연기 시험을 통과했다. 보존된 카메라 파일로 90° 회전을 확인했고, 합성 데이터로 두 조명의 시트 배치, 피부 지도 보정, 속눈썹 행의 연속성, 가르마 가닥의 안내선 인덱스를 확인했다. 작은 UV 차트에서 이웃 검색 결과가 범위를 벗어나던 문제도 이 과정에서 고쳤다.
- 실제 입력의 역렌더링 시간, 1080p p50/p99, 공용 풀·인물별 VRAM, Vulkan 검증 오류, 기존 9장면 0px, Debug 테스트와 `/W4 /WX` 경고는 미검증이다. Debug의 `ctest`는 `fix/test-kill-on-close`의 `scripts/kill_on_close_job.ps1`로 실행한다.
