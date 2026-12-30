# 캐릭터 정식 로드맵 — 인간 3D 모델 3단계 풀스택

- 상태: **확정** (오너 결정 2026-12-29)
- 적용 순서: 1단계 → 2단계 → 3단계. 앞 단계의 완료 기준을 통과한 뒤 다음 단계를 시작합니다.
- 상호작용 물, SimReady 소품 시험은 이 문서와 무관하게 그대로 진행합니다.
- A(GNM) 얼굴 개선(브랜치 `experiment/face-source`)은 **실사 목표 실패로 판정하고 종료**했습니다(오너 결정 2026-12-30). 결과물은 주력 실사 얼굴로 엔진에 넣지 않습니다. 기법과 도구만 [불쾌한 골짜기 3D 머리 모델링 기법](research/uncanny-valley-head-modeling.md)으로 남겼습니다.
- 라이선스 확인일: **2026-12-29**. 원문과 공개 메타데이터만 읽었습니다. 모델·에셋 다운로드, 설치, 약관 동의, 토큰 사용, 빌드는 하지 않았습니다. 법률 자문이 아닙니다.

## 0. 공통 원칙

1. **제외**: 비상업 조건의 FLAME / SMPL / SMPL-X 1-shot 모델, 한국 제외 조항이 있는 Hunyuan3D. 이를 가중치·몸 메시·의존성으로 끌어오는 도구도 그 부분을 쓰지 않습니다. 이 저장소의 기존 금지 목록도 유지합니다.
2. **실존 인물 복제가 목적이 아닙니다.** 사진→3D 피팅에는 **동의 없는 실존 인물 사진을 쓰지 않습니다.** 허용 입력은 (a) AI 합성 얼굴, (b) 이 용도에 명시적으로 동의한 사람의 사진뿐입니다. 입력마다 출처와 동의 근거를 provenance에 남깁니다. 얼굴 인식·신원 식별에는 쓰지 않습니다.
3. 동의받은 사진, 파생 텍스처, 오너 참고 사진, 개인정보는 이 공개 저장소에 커밋하지 않습니다.
4. GPL 코드는 엔진에 넣지 않습니다. 오프라인 도구로 쓸 때도 산출물만 가져옵니다.
5. 새 구성 요소를 들이는 시점에 **코드·가중치·의존성**을 각각 다시 확인하고 `THIRD_PARTY_LICENSES.md`에 고지합니다. 아래 표의 "미확인"은 도입 전에 해소해야 합니다.

## 1단계 — 얼굴 실사 완성

| 순서 | 작업 |
|---|---|
| 1-1 | **실패로 종료(2026-12-30)**: Google GNM Head v4.0 + Blender 헤드리스 반복 수정. 실사 수준에 이르지 못함. 1단계를 이어 갈 새 얼굴 원본·방법은 **미정**(오너 결정 필요) |
| 1-2 | 눈(홍채·각막·눈물막)·구강·속눈썹 알파 카드 파츠 분리 |
| 1-3 | 무료 실사 스캔 디테일 전사: CC0/허용 무료 스캔의 모공·주름 노멀·디스플레이스먼트를 GNM UV에 베이킹 |
| 1-4 | 피부 3단 레이어: Albedo + 모공 마이크로 노멀 + 부위별(T존/볼) Specular·Roughness 마스크 + Separable SSS |
| 1-5 | 1:1 실제 픽셀 타일 크롭 자동 QA |

상태: **완료 기준 미달**. 1-1은 끝났지만 통과한 것이 아니므로 2단계로 넘어가는 조건은 아직 채워지지 않았습니다.

완료 기준: 1:1 타일 크롭 QA를 통과하고, 채택한 모든 에셋의 출처·해시·라이선스가 기록되어 있어야 합니다.

**알려진 위험**: [얼굴 원본 약관 확인](experiments/face_source/LICENSES.md)에서 상업 이용과 공개 재배포가 모두 확인된 스캔급(모공 수준) 얼굴 텍스처를 찾지 못했습니다. 이번 검색에서도 찾지 못했습니다. 1-3에서 적합한 CC0 소스가 없으면 절차적 디테일로 대신하거나 텍스처 구매·촬영을 오너가 결정해야 합니다.

## 2단계 — 사진→3D 복원 · 헤어 · 표정 주름

| 순서 | 작업 |
|---|---|
| 2-1 | GNM Head Prediction: 사진 1장 → GNM 파라미터 피팅 (입력 조건은 0절 2항) |
| 2-2 | 2D 멀티뷰 투영 + De-lighting으로 순수 Albedo 추출 |
| 2-3 | AnyHair + GroomLab → 알파 헤어 카드(LOD0~2) 베이킹 + 비등방성 하이라이트 셰이더 |
| 2-4 | OpenRigLogic 표정 연동 주름(Wrinkle Map) |

- 2-2의 De-lighting 도구는 아직 정하지 않았습니다(**미확인**).
- 2-3에서 알파 카드 베이킹 기능을 두 프로젝트가 제공하는지는 확인하지 못했습니다. AnyHair의 입력은 사진이 아니라 3D 머리 메시입니다. 카드 베이킹은 YunReal 쪽 작업으로 잡습니다.
- 2-4의 OpenRigLogic은 MetaHuman DNA를 읽는 리그 평가기입니다. GNM용 DNA·주름 맵은 직접 만들어야 하며, 가능한지는 **미확인**입니다.
- 2-4의 주름 노멀 블렌딩 셰이더 구조는 3-6(동적 의상·관절 주름)과 공유합니다.

## 3단계 — 전신 바디 · 의상 · 범용 자동화

| 순서 | 작업 |
|---|---|
| 3-1 | Meta Momentum Human Rig(MHR) 주력 전신 바디·리그 |
| 3-2 | MPFB2 오프라인 생성기: 배경 NPC 변주 보조. GPL 코드는 엔진에 넣지 않고 CC0 산출 메시만 추출 |
| 3-3 | GarmentCode 절차적 의상 + 체형 자동 리피팅 |
| 3-4 | UniRig 자동 리깅 + TRELLIS 선택 AI 팩(`pack:mesh-gen`) |
| 3-5 | 극단 포즈(팔 들기·무릎 굽힘·걷기) 자동 QA |
| 3-6 | 실시간 동적 의상·관절 주름(Dynamic Wrinkle Maps) |

### 3-6 실시간 동적 의상·관절 주름 (오너 결정, 착수는 나중)

1. **오프라인 베이킹**(Blender 헤드리스 + GarmentCode): 팔 굽힘·허리 숙임 등 대표 포즈의 의상·관절 주름을 노멀 맵으로 자동 베이킹합니다. GarmentCode 전용 시뮬레이터(Warp 포크)는 비상업 조건이라 쓰지 않습니다(라이선스 표 참고). 그 밖에 새로 들이는 도구는 착수 시 라이선스를 확인합니다.
2. **런타임**(GPU 스키닝 셰이더): 무거운 천 물리 대신, 휴지 포즈 대비 정점 간 거리의 압축률(Vertex Tension)을 자동 계산해 기본 노멀과 주름 노멀을 실시간으로 블렌딩합니다. 관절별로 본 마스크를 수동 연결하는 공수를 없앱니다.
3. **셰이더 공유**: 2-4의 얼굴 표정 주름(OpenRigLogic Wrinkle Map)과 같은 주름 노멀 블렌딩 셰이더 구조를 씁니다.

백로그:

- 대표 포즈 목록 확정과 포즈별 주름 노멀 맵 자동 베이킹
- GPU 스키닝 셰이더의 Vertex Tension 계산
- 2-4와 공유하는 주름 노멀 블렌딩 셰이더

완료 기준:

- 대표 포즈의 주름 노멀 맵이 수작업 없이 헤드리스로 베이킹됩니다.
- 휴지 포즈에서는 주름 노멀이 섞이지 않고, 대표 포즈에서는 압축된 부위에 주름이 나타납니다.
- 관절별 수동 본 마스크 없이 동작합니다.
- 얼굴 표정 주름과 의상·관절 주름이 같은 블렌딩 셰이더 구조를 씁니다.

## 라이선스 표

판정: **확인** = 원문·공식 메타데이터에서 조건을 읽음 / **주의** = 읽었고 제한·예외가 있음 / **미확인** = 근거를 읽지 못했거나 조사하지 않음.

| 항목 | 코드 | 가중치·데이터 | 의존성·부속 |
|---|---|---|---|
| [GNM Head v4.0](https://github.com/google/GNM) | **확인** Apache-2.0 | **확인** Apache-2.0([HF](https://huggingface.co/google/gnm-v4), 게이트 없음) | **주의** 사람 피부 텍스처 없음. 학습 스캔의 피촬영자 동의는 미확인 |
| Blender(오프라인 도구) | **주의** GPL. 엔진에 포함하지 않음 | 해당 없음 | 산출물만 사용 |
| 피부 레이어·Separable SSS | **미확인** 참조 구현을 정하지 않음. 외부 코드를 옮기면 그때 확인 | 해당 없음 | — |
| 실사 스캔 디테일 소스 | 해당 없음 | **미확인** 적합한 CC0 스캔급 소스를 찾지 못함 | **주의** 3D Scan Store 무료 머리는 개인용 전용. LeePerrySmith(CC BY 3.0)는 실존 인물 스캔. Ten24 무료 머리는 약관 미확인 |
| [GNM Head Prediction](https://github.com/google/GNM/blob/main/gnm/prediction/README.md) | **확인** 존재함(2026-12 공개), Apache-2.0 | **확인** Apache-2.0. 랜드마크(GLR)·회귀(GMR) 모델 카드에 명시. 학습 데이터는 "동의받은 촬영 + 합성" | **주의** `tensorflow`·JAX·Mitsuba 등 [pyproject](https://github.com/google/GNM/blob/main/pyproject.toml) 목록과 영상용 `ffmpeg`의 라이선스는 개별 **미확인**. 모델 카드상 생체 감시·신원 식별은 범위 밖. 가중치 1.6~1.9 GB |
| De-lighting / 멀티뷰 투영 | **미확인** 도구 미정 | **미확인** | — |
| [AnyHair](https://github.com/baitouwuya/any-hair) | **주의** Apache-2.0 선언이나 `LICENSE` 본문이 표준과 다르고 GitHub가 `NOASSERTION`(v1.3.0 기준 기록) | 가중치 없음으로 보임(**미확인**) | Blender 애드온 형태의 배포 조건은 **미확인**. 최신 버전은 도입 때 재확인 |
| [GroomLab](https://github.com/thekesslereffect/groomlab) | **주의** 본체 Apache-2.0, **Blender 애드온은 GPL-3.0-or-later** | **주의** 샘플 에셋은 CC BY 4.0 등 별도 | 상표 제외. 서드파티 고지 확인 필요 |
| [OpenRigLogic](https://github.com/EpicGames/OpenRigLogic) | **확인** MIT | **주의** 샘플 에셋·Faceboard는 Fab Standard License로 **MIT가 아님** | MetaHuman DNA·에셋은 별도 EULA(기존 금지 유지). 저장소 내 서드파티 의존성은 **미확인** |
| [MHR](https://github.com/facebookresearch/MHR) | **확인** Apache-2.0 | **확인** Apache-2.0(데이터 묶음 동봉 `LICENSE`, `THIRD_PARTY_LICENSES.md` 기록) | **주의** `tools/mhr_smpl_conversion`과 SMPL/SMPL-X는 비상업이라 쓰지 않음 |
| [MPFB2](https://github.com/makehumancommunity/mpfb2) | **주의** GPL-3.0. 엔진 미포함 | **확인** 동봉 에셋 CC0, 팀은 산출물에 권리를 주장하지 않음([LICENSE.md](https://github.com/makehumancommunity/mpfb2/blob/master/LICENSE.md)) | **주의** 외부 에셋 팩(사용자 제출물)은 파일별 라이선스·출처 확인 |
| [GarmentCode](https://github.com/maria-korosteleva/GarmentCode) | **확인** MIT | 해당 없음 | **주의** 전용 시뮬레이터 [Warp 포크](https://github.com/maria-korosteleva/NvidiaWarp-GarmentCode)는 **연구·평가 전용(비상업)**. CGAL(GPL)·CairoSVG(LGPL)·SMPL 기반 몸 메시도 제외. 지금은 재봉 패턴 생성만 사용. 드레이핑·리피팅은 자체 XPBD 등으로 대체해야 함 |
| [UniRig](https://github.com/VAST-AI-Research/UniRig) | **주의** MIT. 단 `src/model/michelangelo/`는 GPL-3.0(기존 기록: 받지 않음) | **주의** [HF](https://huggingface.co/VAST-AI/UniRig) 표기 MIT. 공개분은 Articulation-XL2.0 학습 뼈대 모델이며 학습 데이터 조건은 **미확인** | `spconv`(Apache-2.0)·`torch_scatter`(MIT). `flash-attn`·Blender VRM 애드온 등은 도입 때 확인 |
| [TRELLIS](https://github.com/microsoft/TRELLIS) | **주의** 본체 MIT, 하위 모듈 예외 | **확인** MIT([TRELLIS-image-large](https://huggingface.co/microsoft/TRELLIS-image-large)). 학습 데이터 유래 위험은 별개 | **비상업 의존성 있음**: 공식 `setup.sh`가 `nvdiffrast`(연구·평가 전용), `diffoctreerast`·`diff-gaussian-rasterization`(Gaussian-Splatting 계열 연구 전용)을 설치할 수 있음. `pymeshfix`·`igraph`는 GPL 계열로 알려짐(미확인). YunReal 팩은 메시 경로만 쓰고 앞의 셋을 설치하지 않음([상세](experiments/exp_d_trellis_bridge/LICENSES.md), `THIRD_PARTY_LICENSES.md`) |

## 저장소에 이미 있는 것

도입을 처음부터 하지 않아도 되는 부분입니다. 버전·범위는 `THIRD_PARTY_LICENSES.md`가 기준입니다.

- MHR v1.2.2(`pack:body`), MPFB2 CC0 데이터
- GroomLab·AnyHair의 일부 알고리즘을 옮긴 가닥 머리카락(Phase J-1)
- GarmentCode 패턴(`pack:garment`), UniRig(`pack:autorig`), TRELLIS 메시 경로(`pack:mesh-gen`)
