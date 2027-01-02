# LOD 시각 QA와 GPU 비용 추정

출처: Rare-Works/game-assets(MIT, 커밋 `95e644cd`)의 `docs/lod-quality·scene-budgets·texture-memory·web-instancing`. YunReal용 도구 `tools/lod_qa/`로 다시 구현했다.

## 절차

1. `mesh.optimize`로 LOD를 만든 뒤, 원본과 LOD GLB를 `tools/lod_qa/lod_qa.py original.glb lod1.glb`로 잰다(CPU만, Blender 불필요. numpy·pillow 필요). 종료 코드 1은 경고다.
2. `silhouette`(세 방위 12° 시점에서 한쪽에만 있는 전경 ≥2%), `colour`(9×9 패치에 원본 5×5 색 범위를 80 넘게 벗어난 픽셀 ≥20) 표시가 뜨면 비율을 높여 다시 만들고, 게임의 실제 시청 거리에서 움직여 확인한다.
3. 색 경계(UV 스케일이 다른 두 색)가 있는 메시는 UV 가중치·경계 고정 단순화를 먼저 시험한다.

## 경고의 성격

위 2% / 80 / 20은 **업스트림이 웹 에셋(Blender 렌더)에서 정한 휴리스틱**이며 YunReal 합격 기준이 아니다. 실측(자체 시험 메시): 허리선 이동 1.47% 이상은 잡았고 1.0%(50×50 격자)는 놓쳤다. 스키닝·애니메이션 자세·법선/거칠기 맵은 검사하지 않는다.

## 비용 추정 (`draws`·`triangles`·`texture_mib_with_mips`)

- 텍스처는 RGBA8 전체 밉 체인 추정이다(4096² = 85.3 MiB). 압축 포맷(BC)·스트리밍을 반영하지 않으므로 실제 VRAM은 `render.profile_frame`의 `vram_used_mb`로 본다.
- 파일 크기가 작아도 GPU 메모리는 크다. 줄이기 전에 가까이서 화면을 비교한다.

## 웹 기준과 YunReal 기준 구분

| 항목 | 웹(three.js, 업스트림) | YunReal |
|---|---|---|
| 드로우 경고 | 추정 600 초과 | 근거 있는 값 없음 |
| 삼각형 경고 | 패스당 2,000,000 초과 | 근거 있는 값 없음 |
| 프레임 판정 | 대상 기기에서 측정 | `yunreal-perf`의 `perf_gate.py` 예산 |

YunReal에서 드로우·삼각형 한계를 새로 만들려면 대상 장면 실측과 `perf_gate` 예산 근거를 남긴다. 웹 기준을 그대로 옮기지 않는다.

## 반복 소품 (인스턴싱)

정적이고 형상·재질을 공유하는 반복물은 인스턴싱 후보다. 인스턴스 묶음은 통째로 컬링되므로 **함께 보이는 구역(방·도로 구간) 단위로 나눈다**. 한 구역에서 1묶음이 7,680삼각형을 내던 예가 구역 분할 시 960이었다(업스트림 web 시험). YunReal의 효과는 `render.profile_frame`으로 확인한다.
