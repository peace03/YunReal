# Phase I-1 — 오프라인 3D AI 팩 3종 (autorig · garment · mesh-gen)

측정 환경: RTX 3070 Laptop 8 GB, Windows 11, 2026-12-25. 다른 워커가 같은 PC를 함께 쓰는 동안 측정한 값이라 **시간은 참고치**입니다(VRAM 값은 프로세스 자체 할당량).

## 결론

| 팩 | 결과 | 오프라인 증명 |
|---|---|---|
| `pack:autorig` (UniRig) | 동작 | 정적 메시 → 골격 + 스킨 → `character.condition` → ozz 걷기 |
| `pack:garment` (GarmentCode) | 동작(품질 한계 있음) | 패턴 파라미터 → 사각 메시·UV·봉제선 → XPBD → 걷는 캐릭터 |
| `pack:mesh-gen` (TRELLIS) | **8 GB에서 동작** | 이미지 → GLB → Asset Conditioner → 엔진 캡처(검증 오류 0) |

세 팩은 모두 오프라인 저작 도구입니다. 엔진 변경은 `engine/animation`의 재봉 의복 로더(C++ API)뿐이고, 호출하지 않으면 실행 경로와 픽셀이 바뀌지 않습니다.

## 캡처

- 전체: `%LOCALAPPDATA%\YunReal\phase_i_shots\i1_*`
- 대표: `shots/i1_meshgen_inputs.jpg`(입력), `shots/i1_meshgen_engine_lit.jpg`, `shots/i1_autorig_ozz_walk.jpg`(위: 샘플 안드로이드, 아래: TRELLIS 안드로이드), `shots/i1_garment_walk_front.jpg`

## mesh-gen

입력은 직접 렌더한 투명 배경 이미지 2장(CC0 샘플 안드로이드, 절차 버섯)입니다.

| 단계 (예약 VRAM 최대, MiB) | 버섯 | 안드로이드 |
|---|---|---|
| DINOv2 조건 | 1282 | 1282 |
| sparse structure flow | 1266 | 1266 |
| sparse structure decoder | 358 | 358 |
| structured latent flow | 1826 | 1276 |
| mesh decoder | 5416 | 1060 |
| 활성 복셀 | 19,029 | 3,207 |
| 원본 → 감량 삼각형 | 945,496 → 30,000 | 163,952 → 29,998 |
| 전체 시간 | 499 s | 269 s |

- 첫 시도는 mesh decoder에서 OOM이었습니다(상한 7400 MiB, 예약 7382 MiB). 업스트림 FlexiCubes가 256³ 조밀 격자를 GPU에 상주시키기 때문입니다. 추출을 CPU로 옮겨 해결했습니다(양자화는 필요 없었습니다).
- Asset Conditioner: 30k 삼각형, BC7 albedo. 경고는 비다양체 에지 6개(버섯) / 2개(안드로이드)입니다.

## autorig

| 입력 | 관절 | 골격 / 스킨 시간 | 예약 VRAM (MiB) | 휴머노이드 |
|---|---|---|---|---|
| 샘플 안드로이드 (13,380 정점) | 52 | 38 s / 18 s | 6040 / 3502 | 예 |
| TRELLIS 안드로이드 (15,003) | 52 | 96 s / 21 s | 6040 / 3502 | 예 |
| TRELLIS 버섯 (14,997) | 3 | 48 s / 81 s | 4208 / 3524 | 아니오 (GLB 로드 확인) |

- ozz 대 스칼라 걷기 최대 위치 차이: 0.54 mm / 0.61 mm (E2의 양자화 한계 약 0.6 mm와 같은 수준).
- 컨디셔너 QA는 통과하지 못합니다. 기존 MPFB 샘플 캐릭터도 같은 검사에 실패합니다(`IMPOSSIBLE.md` 2).

## garment

`tshirt_skirt` 기본 설계를 샘플 안드로이드 치수(가슴 92.7, 허리 71.7, 엉덩이 102.2 cm)로 생성하면 8 패널, 2,526 정점, 2,270 사각형, 봉제 180쌍입니다.

| 의복 | 노드 | stretch p99 | 종료 시 캡슐 안 노드 |
|---|---|---|---|
| tshirt | 788 | 0.81 | 5 |
| tshirt_skirt | 2352 | 0.93 | 2 |
| skirt | 1314 | 0.85 | 0 |
| pants | 1225 | 0.88 | 0 |

바꾼 것과 이유:

- GarmentCode는 앞·뒤 패널을 몸 양쪽에 떨어뜨려 둡니다(봉제선 간격 최대 55 cm). 그대로 올리면 stretch p99가 5.5~9.7이었습니다. 로더에 rest pose 조립 단계(400회 투영, 몸 표면 충돌)를 넣었습니다.
- 캡슐 반지름은 뼈 별 백분위(다리 80, 몸통 65, 팔 45)입니다. 45는 몸이 뚫고 나오고, 80은 몸통이 부풀고 늘어납니다.

## 라이선스

| 구성 요소 | 코드 | 가중치 | 처리 |
|---|---|---|---|
| UniRig 6793c664 / 36842e2b | MIT, 단 `src/model/michelangelo`는 **GPL-3.0** | MIT | GPL 폴더는 sparse checkout에서 제외, 인코더 자체 구현 |
| GarmentCode 3b3c23cf | MIT | 없음 | Warp 포크·CGAL(GPL)·CairoSVG(LGPL)·SMPL 몸 메시 미설치 |
| TRELLIS 193e0502 / 25e0d31f | MIT | MIT | 연구용 렌더러(nvdiffrast, nvdiffrec, diff-gaussian-rasterization, diffoctreerast)와 easydict(LGPL-3.0) 미설치 |
| DINOv2 7764ea0f | 백본 Apache-2.0, 저장소 일부는 **비상업**(Cell-DINO CC BY-NC, X-Ray DINO 연구 전용) | Apache-2.0 | 처음에는 통째로 받아 `hubconf.py`가 비상업 코드를 import했습니다. 수정: 제외하고 백본만 직접 import. 익명 다운로드 |
| FlexiCubes 815e075a | Apache-2.0 | — | |

- 비상업 코드 제외 후 재검증(2026-12-25): 설치된 소스와 git blob의 검색 결과는 README 언급뿐입니다. `mesh-gen` GPU 1회 성공(직접 그린 버섯 입력, 29,998 삼각형, 예약 VRAM 최대 1596 MiB, 117.5 s). 실행 중 import·open한 파일 4,501개에 비상업 헤더는 없고 `cell_dino`·`xray_dino`·`hubconf`·Gaussian `general_utils` 모듈도 없습니다.
- 약관 게이트는 만나지 않았습니다. 토큰을 읽거나 쓰지 않았습니다.
- 업스트림과 다른 점: UniRig 저장소 루트는 MIT라고 표시하지만 GPL 폴더를 포함합니다. UniRig `requirements.txt`의 `bpy`도 GPL입니다.
- AI SBOM은 세 팩 모두 `production`입니다. 가중치의 학습 데이터(Objaverse-XL 계열)는 객체별 라이선스가 섞여 있고, 배포자는 가중치를 MIT로 공개합니다. 이 점은 `packs.json`의 `x_sbom_note`에 적었습니다.
- 전이 의존성 `certifi`(MPL-2.0), `tqdm`(MPL-2.0 AND MIT)은 허용 목록 밖입니다(`pack:motion`, `pack:tts-ko`에도 있습니다). 사용자 캐시에만 설치합니다.

## 엔진 게이트

리베이스 후 트리(`origin/main` 5a426b5)에서 쟀습니다.

`perf_gate`(`pathd_ms1`, 1080p, 3회): **PASS**, 정상 상태 파이프라인 생성 0, 검증 오류 0.

| 케이스 | p50 / p99 (ms) | 비고 |
|---|---|---|
| pathd_d12_player | 13.22 / 14.92 | 정식 경로 D |
| pathd_d12_review_cam | 13.24 / 15.14 | 정식 경로 D |
| ms1_coast / canyon / meadow | 4.38 / 1.95 / 2.56 (p50) | stage3 에셋을 복원하지 않아 **실제 장면 비용이 아닙니다** |

- 경로 D 복원에는 `prepare_path_d.ps1`만으로는 부족합니다. `assets_d10.urls.txt`를 추가로 받고 `scene_d5`~`scene_d12` 단계를 실행해야 d12 참조가 모두 채워집니다. 재생성이 추적 파일을 고치므로 끝난 뒤 되돌렸습니다.
- 다른 워커와 같은 PC에서 쟀습니다. 디버그 전체 테스트는 `ctest -j 4`로 1,194개를 돌렸고 1개(`ECR-G09 streaming 1`, 타이밍)가 실패했다가 단독 재실행에서 통과했습니다. 4개는 건너뜀(Steam Audio 3, VFX 플립북 1)입니다.

## 다시 실행

각 팩 `README.md`를 보세요. 엔진 쪽 숨김 테스트:

```powershell
$t = "build\windows-msvc-debug\tests\unit\anim_vfx\yr_anim_vfx_tests.exe"
$env:YR_I1_GARMENT = "a.garment.json;b.garment.json"; $env:YR_I1_SHOTS = "out"; & $t "[i1-garment]"
$env:YR_I1_SOURCES = "a.source.json"; & $t "[i1-autorig]"
$env:YR_I1_GLB = "mushroom.glb"; & $t "[i1-autorig-glb]"
```

## 디스크

| 항목 | 크기 |
|---|---|
| autorig 가중치 / venv | 5.8 GB / 5.1 GB |
| mesh-gen 가중치 / venv | 3.9 GB / uv 캐시와 하드링크 |
| garment | 0.2 GB |

`python scripts/yunreal.py setup --clean-cache autorig,mesh-gen,garment`로 지웁니다.
