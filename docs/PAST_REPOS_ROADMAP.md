# 과거 참고 레포 선별 적용 로드맵

- 상태: **등록** (오너 결정). 트랙 A(3·4·5순위)는 이 브랜치에서 구현했고, 트랙 B(1·2·6순위)는 **구현하지 않았습니다.**
- 확인일 2027-01-03. 커밋은 확인 시점의 기본 브랜치 HEAD입니다. 라이선스는 GitHub 표기와 최상위 `LICENSE`로 확인했으며 법률 검토는 아닙니다.
- 원본의 코드·README·스킬 문서는 자료로만 읽었습니다. 통째로 복사하지 않습니다.

## 순위표

| 순위 | 출처(커밋) | 라이선스 | YunReal 적용 지점 | 트랙 |
|---|---|---|---|---|
| 1 | nv-tlabs/kimodo `MotionCorrection/` (`e1c219c9`) | Apache-2.0 | `engine/animation`의 ozz 위 궤적 보정·발 미끄러짐 방지 | B |
| 2 | dxu/wobble-fx `make-it-pretty/`, `make-it-work/dismemberment` (`480c4a6d`) | MIT | 날씨·VFX(`yunreal-world`·`yunreal-vfx-material`), 전투 타격감(`yunreal-combat-feel`) | B |
| 3 | Prithvi-Web/cinematic-city-blender matchmove·3·8·9·14장 (`2ccee28e`) | MIT | `tools/matchmove/`, reference-score 카메라·조명 정합 | **A 완료** |
| 4 | azakhary/humanoit `skills/`, `docs/` 텍스트 (`95906574`) | MIT(텍스트·스킬 로직만) | `yunreal-character-anim` references | **A 완료** |
| 5 | Rare-Works/game-assets `scripts/lod_quality/`, 문서 4개 (`95e644cd`) | MIT | `tools/lod_qa/`, `yunreal-asset-mesh`·`yunreal-perf` references | **A 완료** |
| 6 | EddizEge/nobody `src/su`·`fizik`·`yas`·`ses` (`285b40c7`) | MIT(측정표 출처 주의) | 빗물·땀, 연체, 연령, 절차 오디오(`yunreal-audio`) | B |

## 확인 결과와 작업 지시와 다른 점

1. **kimodo**: `InverseKinematics.cpp`, `TrajectoryCorrector.cpp`, `Math/SIMD.h`가 있습니다. 다만 "순수 C++/CMake"는 아닙니다. 최상위 CMake가 Python3·pybind11을 필수로 찾고(없으면 받아 옴), `TrajectoryCorrector`는 Eigen(`Eigen/Sparse`, MPL-2.0)을 씁니다. Eigen은 YunReal 의존성에 없습니다. 코어는 C++17·SSE/AVX(`/arch:AVX`)입니다. YunReal에는 이미 two-bone IK·발 고정(`yunreal/animation/locomotion.hpp`의 `solve_two_bone_ik`, `foot_ik`)이 있으므로 새 가치는 IK보다 **궤적 보정**입니다. `pack:motion`은 kimodo의 다른 커밋(`0c967d38`, 모델 캐시 전용)을 이미 씁니다.
2. **wobble-fx**: 네 예제가 모두 있고 각 폴더에 MIT `LICENSE`가 있습니다. `snow`의 README가 발자국을 설명합니다. `dismemberment`의 걷기 모션은 100STYLE(**CC BY 4.0**)이고 `realistic-water`·`stylized-water`는 Poly Haven(CC0) 스캔을 씁니다. 코드만 이식하고 모션·스캔은 가져오지 않습니다. 물결 격자는 이미 이식돼 있습니다(`THIRD_PARTY_LICENSES.md`).
3. **cinematic-city-blender**: matchmove 9개 스크립트와 지정 문서가 있습니다. 원본 스크립트는 `ffmpeg`/`ffprobe`를 부릅니다. 네트워크·삭제 동작은 없었습니다.
4. **humanoit**: `skills/` 12개와 문서 4개가 있습니다. `LICENSES.md`가 캐릭터·리그·DNA(UE 발행자 약관), NeDO(GPL-3.0), 재배포 불가 텍스처를 별도 조건으로 둡니다. MIT는 텍스트에만 적용해 씁니다.
5. **game-assets**: `scripts/lod_quality/measure.py`는 범용 측정기가 아니라 두 색 격자 실험 스크립트이며 Blender·Node·`gltf-transform`·업스트림 패키지가 필요합니다. 그래서 실행·복사하지 않고 문서의 판정 방법을 다시 구현했습니다. 개발용 MCP로도 이미 고지돼 있습니다.
6. **nobody**: 네 폴더가 있습니다. README에 따르면 얼굴 형상·피부·표정 수치표는 **Gemini가 생성한 가상 인물 초상**에서 측정했고 측정 스크립트는 저장소에 없습니다. `yas`(연령)·`doku` 표를 쓰면 출처를 재현할 수 없으므로 **알고리즘만** 쓰고 표는 가져오지 않는 것을 권합니다. `su`·`ses`의 WebGPU/Web Audio 코드는 YunReal로 다시 써야 합니다. 서드파티 코드 고지(`THIRD_PARTY_NOTICES.md`)의 항목별 라이선스는 **미확인**입니다.

## 트랙 B 권장 순서와 선행 조건 (제안)

1. **kimodo MotionCorrection (CPU만)**. 선행: (a) 기존 `motion_qa`의 발 미끄러짐·관절 튐 수치를 같은 클립 묶음으로 기준선 측정, (b) Eigen(MPL-2.0) 추가를 ADR로 승인하거나 궤적 해법을 자체 구현, (c) Python 바인딩을 뺀 `Math/`+`AnimProcessing/`만 별도 CMake 타깃으로 컴파일(`/W4 /WX`는 서드파티 경고 격리 필요, AVX 요구 확인), (d) 좌표계·단위·루트/발 접촉 입력 형식을 ozz 포즈와 맞추는 변환 계약, (e) 오프라인 클립 가공(`anim.edit`)으로 먼저 붙이고 런타임 적용은 나중.
2. **wobble-fx 눈·발자국, 타격감**. 선행: 날씨 입자 파이프라인 프리웜 규칙, GPU 예산 측정(`perf_gate`) 가능한 시간, CC BY 자산 제외.
3. **nobody 절차 오디오 → 빗물·땀 → 연체**. 선행: 출처 주의 표 제외, 오디오는 WAV 품질 게이트, 연체는 CPU/GPU 비용 상한.
