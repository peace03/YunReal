# 옵션 1 형상 위 3면도 역렌더링

기준은 [옵션 1](../opt1/LOG.md)의 `f261f423`이다. [옵션 2](../mv_opt2/LOG.md)의 PyTorch 래스터러와 [공용 표면 작업](../mv_surface/LOG.md)의 피부·가닥 도구를 사용했다. GNM 케이지·변위와 눈 형상 블롭은 이전 인물 패키지와 바이트 단위로 같다.

## 재질 추정

- 원래 GNM 정합 형상을 고정한다. 가려진 면을 깊이로 걸러 각 뷰의 관측을 UV에 대응시킨다. MediaPipe의 기존 얼굴 기준점과 피부·옷 분류를 쓰며, 이번 단계에는 DAViD 법선 추론이 필요 없다.
- 세 뷰에서 멜라닌·혈액·거칠기·정반사율을 하나로 공유한다. 뷰마다 주광 방향, 넓은 보조광 비율, 노출을 따로 피팅한다. 중성 배경으로 채널 균형을 잡고 흰 셔츠의 확산 반사율 0.80을 노출 기준으로 둔다. 눈, 눈썹, 입술, 윤곽 부근, 포화 픽셀은 피부색 추정에서 제외한다. 어두운 방향의 큰 잔차에는 낮은 가중치를 주어 그림자가 색소로 굳어지는 영향을 줄인다.
- 거칠기 초기값 세 곳에서 시작하고 UV 블록을 나눠 훈련에서 제외한 블록의 오차로 고른다. 기존 색소와 기준 거칠기·정반사율을 고정하고 조명만 다시 맞춘 비교값도 구한다. 셔츠 반사율 가정을 0.70과 0.90으로 바꾼 결과를 로컬 보고서에 함께 쓴다.
- 첫 실시간 렌더에는 피팅값을 바로 넣었다. 밝기는 입력에 가까워졌지만 혈색과 황색기가 빠져 얼굴이 창백해졌고 보호 마스크의 경계에 붉은 얼룩이 드러났다. 이전과 초안의 두 조명에서 얼굴 색상 패치를 추출해 셰이더의 채널 반응을 근사하고, 입력에 대해 색소를 다시 맞췄다. 패치 내부 로그 휘도 범위로 유효 반사 세기를 보정했다. 보호 마스크 경계를 부드럽게 하고 피팅한 거칠기는 유지했다.
- 출력은 미지의 조명과 카메라 처리를 가정한 영상 기반 추정이다. 셔츠 기준에도 음영과 이미지 생성기의 색 보정이 섞일 수 있다. 산소화는 0.80으로 고정했다. 광원 크기와 거칠기, 광량과 정반사율은 서로 대체될 수 있다. 피팅한 GGX 거칠기와 반사율을 실시간 셰이더의 미세 법선 배율과 반사 세기로 옮기는 단계에는 근사가 들어간다. 초기값 및 셔츠 기준을 바꾼 결과는 불확실성의 일부만 보여 준다.

## 결함 분석과 수정

| 현상 | 관찰과 변경 |
|---|---|
| 측면이 덜 돌아감 | 이전 `views.py`는 45°에서만 정면 기준 궤도를 만들었고, 측면에서는 랜드마크로 추정한 자세를 그대로 사용했다. 저장된 측면 카메라의 정면 대비 회전량은 62.25°였다. 입력 뷰의 좌우 방향만 채택하고, 시트의 전후 두 열 모두 정면 카메라에서 90° 회전시킨다. 자유 카메라의 추정에는 3면도 사이의 얼굴 불일치, 가려진 기준점, 초점거리와 얼굴 깊이의 결합이 영향을 줄 수 있다. 형상을 고정하고 90°를 강제한 재투영 오차는 아직 비교하지 않았다. 기존 카메라는 피부 UV 샘플링에 사용한다. |
| 눈 밑 어두운 얼룩 | 이전 도구는 조명 분리 뒤 남은 공간 변화도 색소 지도에 넣었다. 눈 밑의 넓은 멜라닌 상승을 완화하고, 작은 점과 고주파는 남긴다. 실제 얼룩이 형상 음영에도 있는지 재질 패스로 확인이 필요하다. |
| 관자놀이 회색 얼룩 | 여섯 방향의 헤어 투과 텍스처가 2 mm 격자에서 생성되고, 실내광 채널이 피부 반사에도 곱해진다. 투과량을 일시적으로 전부 1로 만든 진단 렌더에서 관자놀이부터 뺨까지 내려가던 회색 띠가 크게 옅어졌다. 동시에 헤어라인 아래 두피가 밝게 드러나 최종은 드러난 관자놀이와 바깥 볼만 완화했다. |
| 가르마 사이 두피 틈 | 가르마 양쪽에 같은 쪽 안내선의 흐름을 옮겨 심고 시작 부분의 가닥 퍼짐을 줄였다. 뿌리 간격만 검사한 첫 버전은 안내선 2개를 추가했다. 두피 위 가닥 사이의 공간도 측정해 23개를 추가했다. 새 가닥의 투과량은 이웃 안내선 값을 재사용했다. |
| 속눈썹 밀도·곡률 | 기존 가닥 표에서 큰 간격을 찾고 눈꺼풀 UV 위에 가닥을 보충한다. 가닥 방향과 곡률을 새 뿌리의 기저로 옮기며, 윗속눈썹의 좌우 흔들림을 줄인다. 인물 포맷의 속눈썹 연속 구간과 긴 머리카락의 시작 인덱스를 함께 맞춘다. |
| 옆머리에 가려진 귀 | 기존 형상에는 귀 뒤로 넘긴 다발이 없어, 실제 90° 시트에서 가르마 보정 효과와 함께 확인한 뒤 손볼 부분이다. |

## 로컬 실행

`$inputSheet`, `$models`, `$nobody`에는 각각 로컬 3면도, 기존 MediaPipe 모델 폴더, 라이선스 문서에 기록한 MIT 원작의 데이터 폴더를 지정한다. 원본에서 자를 세 패널의 경계는 정합 파일의 뷰별 너비에서 구한다. 기존 GNM 풀과 인물, 정합 형상, 헤어 안내선은 `opt1\keep`에서 읽고 기존 MV 옵션 2의 UV 배치 파일을 재사용한다.

```powershell
$base = Join-Path $env:LOCALAPPDATA 'YunReal'
$old = Join-Path $base 'opt1/keep'
$out = Join-Path $base 'opt1_inv'
$work = Join-Path $out 'work'
$uv = Join-Path $base 'mv_opt2/keep/uv_r9.npz'
New-Item -ItemType Directory -Force $work, "$out/keep", "$out/sheet" | Out-Null
python -I tools/trellis_head/panels.py registered $inputSheet "$old/refined.npz" "$work/input"
python -I tools/mv_recon/view_inputs.py skin "$work/input/views.json" $models "$work/masks"
python -I tools/trellis_head/inverse_skin.py $old "$work/input/views.json" "$work/masks" $nobody "$work/fit.npz" "$out/keep/fit-report.json"
python -I tools/trellis_head/inverse_finish.py $old "$work/fit.npz" "$out/keep/portrait.yhuman"
python -I tools/trellis_head/views.py "$old/refined.npz" $uv "$work/masks" right "$work/views.json" "$work/squares.json" --profile-90

$cli = 'build/windows-msvc-release/apps/yunreal_cli/yunreal_cli.exe'
& $cli portrait-review --views "$work/views.json" --out "$work/before" --pool "$old/pool.yhpool" --person "$old/h2.yhuman" --hair --measure 150
& $cli portrait-review --views "$work/views.json" --out "$work/draft" --pool "$old/pool.yhpool" --person "$out/keep/portrait.yhuman" --hair --measure 150
python -I tools/trellis_head/calibrate_skin.py "$work/fit.npz" "$out/keep/fit-report.json" "$work/input" "$work/masks/front.npz" "$work/squares.json" $nobody "$work/before" "$work/draft" "$work/calibrated.npz" "$out/keep/calibration.json"
python -I tools/trellis_head/inverse_finish.py $old "$work/calibrated.npz" "$out/keep/portrait.yhuman"
& $cli portrait-review --views "$work/views.json" --out "$out/keep/render" --pool "$old/pool.yhpool" --person "$out/keep/portrait.yhuman" --hair --measure 150
python -I tools/trellis_head/sheet.py compare "$work/squares.json" "$work/input/views.json" "$work/before" "$out/keep/render" _soft "$out/sheet/softlight.png"
python -I tools/trellis_head/sheet.py compare "$work/squares.json" "$work/input/views.json" "$work/before" "$out/keep/render" - "$out/sheet/studio.png"
```

입력·크롭·마스크·시트·가중치·피팅 결과와 입력에 대한 수치는 로컬에 둔다. 검증 후 작업 폴더와 임시 환경·가중치·캡처를 정리하고 최종 시트와 렌더를 로컬 산출물 위치에 남긴다.

## 실측

RTX 3070 Laptop GPU 8 GiB, Vulkan SDK 1.4.363.1, 1920×1080 헤드리스 Release다. 각 뷰에서 96프레임을 버리고 150프레임을 재는 캡처를 전후 각각 3회 돌렸고(실행 순서 번갈아), 표는 GPU 패스 시간 합계의 p50·p99를 회차별로 구한 뒤의 중앙값(ms)이다. 스튜디오 구도가 기본이다.

| 구도 | 옵션 1 이전 | 이번 최종 |
|---|---:|---:|
| 정면 | 9.42 / 13.32 | 9.32 / 12.17 |
| 45° | 10.11 / 12.32 | 10.13 / 13.20 |
| 90° | 11.34 / 15.10 | 11.50 / 15.28 |
| 눈 1:1 | 18.03 / 18.66 | 18.39 / 22.47 |
| 코 1:1 | 13.40 / 17.77 | 13.64 / 17.66 |
| 피부 1:1 | 16.24 / 20.00 | 16.37 / 18.83 |
| 헤어 1:1 | 15.96 / 19.84 | 16.97 / 20.06 |
| 정면 소프트라이트 | 9.19 / 11.39 | 9.52 / 12.77 |

p50 차이는 −0.10~+0.36 ms이고, 헤어 1:1만 +1.01 ms다. 이 뷰는 회차 간 편차도 1.6 ms여서 증가분을 확정할 수 없다. p99는 노트북 GPU 클럭 변동으로 양쪽 모두 흔들려 개선·악화를 판정하지 않는다. 눈·피부·헤어 접사는 이전부터 16.7 ms 안팎이거나 넘는다. CPU 벽시계와 전체 뷰 값은 로컬 `performance.json`에 있다.

| 항목 | 결과 |
|---|---|
| 공용 풀 VRAM | 523.53 → 523.67 MiB |
| 인물별 VRAM | 115.74 → 115.76 MiB |
| 렌더 프로세스 VRAM | 741.61 → 741.73 MiB |
| 역렌더링 | 115.7초. UV 래스터, 후보 초기값 세 개, 기존 재질 비교 피팅, 셔츠 가정 민감도 두 회 포함 |
| Vulkan 검증 오류 | 전후 각 14개 뷰에서 0 |
| 기존 9장면 | D12, Upsilon 3종, Skyline 42 3종, 엔진 VFX 불·연기. 16개 카메라 모두 0 px, Vulkan 오류 0 |
| Debug `ctest` | 1328개 중 실패 0, skip 4개. 여러 묶음으로 나눠 실행했고, 스크립트 테스트 41건은 `npm ci` 뒤 재실행해 통과 |
| 컴파일 경고 | 저장소 코드 0건 (서드파티 `_deps` 경고와 `D9025` 옵션 재정의 안내는 제외). 이번 변경에는 C++ 코드가 없다 |

기준 커밋부터 바뀐 파일은 오프라인 도구와 문서다. 따라서 기존 장면은 실행 파일과 셰이더가 같은 상태에서, 각 캡처를 새 프로세스로 두 번 실행해 비교했다. 1920×1080에서 48프레임을 그린 뒤 `lit` AOV를 픽셀 단위로 검사했다.

## 시트 육안 판정

두 조명의 렌더를 정면·45°·90°와 접사에서 직접 확인했다. **전체적으로 개선 폭은 작고, 입력 인물과의 닮음은 여전히 크게 부족하다.**

| 결함 | 판정 | 근거 |
|---|---|---|
| 눈 밑 어두운 얼룩 | **거의 그대로** | 아래 눈꺼풀 아래의 어두운 띠가 두 조명에서 남는다. 뺨 쪽 붉은 기와 색 경계만 약간 약해졌다. |
| 관자놀이 회색 | **부분 개선** | 45°에서 눈 옆 회색 얼룩이 옅어졌다. 뺨에서 턱으로 내려가는 딱딱한 명암 경계는 피부 접사에서 그대로 보인다. |
| 가르마 틈 | **개선 안 됨(육안)** | 안내선 25개를 추가했지만 정수리의 쐐기형 틈은 시트 거리에서 전후 차이를 찾기 어렵다. |
| 얇은 속눈썹 | **개선 안 됨(육안)** | 접사에서 가닥 몇 개가 늘었을 뿐이다. 입력의 진하고 긴 속눈썹과는 거리가 멀다. |
| 피부색·광택 | 혼재 | 붉은 얼룩은 줄었으나 스튜디오에서 이전보다 창백해져 혈색이 입력보다 부족하다. 소프트라이트의 볼 반사점은 남는다. |
| 귀·측면 | 그대로 | 옆머리가 귀를 완전히 덮고, 깊이와 헤어 실루엣이 입력과 다르다. |

다음에 손댈 순서는 아래 눈꺼풀 형상(색 보정으로는 안 됨), 속눈썹 굵기·길이·뭉침, 가르마·귀를 포함한 헤어 안내선이다.

## 자가 개선 기록과 남은 검증

- 같은 측면 행에서 입력과 두 렌더의 각도 의미가 달라지던 문제를 분리했다. 피팅용 카메라는 예전 UV 대응을 쓰고, 비교 렌더에는 같은 90° 카메라와 조명을 두 인물 모두에 적용한다.
- 실제 입력의 첫 실행에서 정합 파일의 정면 우선 순서를 원본의 왼쪽부터 읽는 순서로 해석해 자른 폭이 한 픽셀 어긋났다. 이제 이름으로 좌·정면·우 패널을 찾아 잘라 내며 이미지 크기도 확인한다.
- 얼룩은 색소와 헤어 투과에서 각각 국소 보정했다. 첫 실시간 시트에서 발견한 색 경계 때문에 피부 맞춤을 렌더 색공간에서 한 번 더 검증했다.
- 헤어 투과만 끈 진단으로 회색 띠의 한 원인을 확인했다. 눈 밑 그림자는 진단에서도 남았다. 아래 눈꺼풀 형상을 유지하는 범위에서는 그 띠를 완전히 제거하지 못했다.
- Python 구문 검사와 가벼운 연기 시험을 통과했다. 보존된 카메라 파일로 90° 회전을 확인했고, 합성 데이터로 두 조명의 시트 배치, 피부 지도 보정, 속눈썹 행의 연속성, 가르마 가닥의 안내선 인덱스를 확인했다. 작은 UV 차트에서 이웃 검색 결과가 범위를 벗어나던 문제도 이 과정에서 고쳤다.
- Debug의 `ctest`는 `fix/test-kill-on-close`의 `scripts/kill_on_close_job.ps1`로 실행한다.
- 새 워크트리에는 `sdk/ts/node_modules`가 없어 `ctest`의 스크립트 테스트가 `tsc.cmd`를 못 찾고 실패한다. 테스트 전에 `sdk/ts`에서 `npm ci`를 실행한다.
- Debug 빌드는 테스트 실행 파일을 동시에 링크하다가 `LNK1102`(메모리 부족)로 한 번 멈췄고, 증분 빌드를 다시 돌려 통과했다.
- Debug `ctest` 1328개는 GPU 잠금 25분 안에 끝나지 않는다(1~664번만 67분). 처음부터 작은 범위로 나눠 실행해야 한다. 이번 실행의 첫 두 묶음은 이 제한을 넘겼다.
