# 경로 D 재측정 (D6): 유지된 저비용 기법 ①③⑤를 켠 상태

헌장: [`CHARTER.md`](CHARTER.md). 앞 시험: [`LOG_D5.md`](LOG_D5.md)(13/14, 16.44 ms). 기법 기록: [`../cheap_fake_rendering/REPORT.md`](../cheap_fake_rendering/REPORT.md).

## 결론 (한 줄)

①③⑤를 켠 main(01967d6)에서 D5 장면을 같은 앵글로 다시 쟀다. 프레임 시간은 D5와 같은 수준이고(MCP 측정 p50 16.41 ms), 실사도는 **13/14로 변화 없음**이다.

## ③ 판정 수정

- 오너 결정으로 ③ 일반 메시 임포스터의 판정을 드로 기준에서 GPU ms 기준으로 바꿨다. 메시 경로가 이미 인스턴싱이라 드로 80% 감소 기준이 맞지 않는다.
- 근거: gbuffer+그림자 0.492 ms → 0.160 ms(67.5% 절감, 목표 50% 초과). 판정은 **GPU ms 기준 충족, 유지**다.
- ③은 엔진에 원래 있던 임포스터 경로라 되돌릴 코드 변경이 없었다. 코드는 바꾸지 않았고 [`REPORT.md`](../cheap_fake_rendering/REPORT.md)·[`IMPOSSIBLE.md`](../cheap_fake_rendering/IMPOSSIBLE.md)의 문구만 고쳤다.

## 측정 조건

- 엔진: main 01967d6(①플립북 빌보드, ⑤반해상도 효과 포함, ③은 기존 임포스터). 릴리스 빌드, 장면은 D5 최종(`forest_cabin_d5.yun.scene.json`)을 `tools/prepare_path_d.ps1` 순서로 다시 만든 것.
- 1920×1080, 같은 앵글 두 가지: 플레이어 시작 시점, `review_cam`(시안 구도).
- 배경 GPU 부하: 측정 도구가 회차마다 직전에 `nvidia-smi`로 기록했다. 이번 세션은 D5처럼 0%가 아니었다. GPU 사용률 4~31%, 메모리 352 MiB였고 상주 프로그램은 입력 장치 에이전트 하나뿐이었다. 다른 프로세스가 GPU를 쓰고 있었을 가능성이 있다.

## 프레임 시간

**MCP 측정**(`cheap_fake_rendering/tools/mcp_bench.py`, 300프레임 p50, 변형을 번갈아 3회, 설정 `steps/bench_pathd_d6.json`):

| 앵글 | 회차별 p50 (ms) | 중앙값 | 같은 방법의 ①~⑤ 이전 기준선(d0f224f) |
| --- | --- | --- | --- |
| 플레이어 시점 | 16.385 / 16.411 / 16.413 | **16.41** | 16.53 |
| review_cam | 16.613 / 16.615 / 16.624 | **16.62** | 16.72 |

- GPU 평균: 플레이어 15.49 / 15.14 / 15.16 ms. 검증 오류 0.
- 패스 구성은 기준선과 같다(foliage_gbuffer 5.29, 식생 그림자 4개 1.51/1.48/1.36/1.15, deferred 1.03). 새 기법의 패스는 `vfx_effects_draw` 0.027 ms 하나뿐이다.

**벽시계 측정**(`scene_d/tools/bench.ps1`, 960−60프레임 ÷ 900, D5와 같은 방식):

| 세션 | 회차별 (ms) | 중앙값 | GPU 평균 |
| --- | --- | --- | --- |
| 1차 | 12.37(이상값) / 17.78 / 17.74 | 17.74 | 15.9~16.5 ms |
| 2차 | 17.15 / 17.66 / 17.57 | **17.57** | 16.3~16.4 ms |

- D5 기록은 16.44 ms(배경 0%)다. 이번 벽시계 값은 17.6 ms 안팎으로 1.1 ms 높다.
- 해석은 조심해야 한다. 같은 날 배경 부하가 0%가 아니었고(위), 같은 방식의 D5 대조군(D5 커밋 빌드)은 이번에 돌리지 않았다. GPU 쪽 측정(MCP p50)은 기준선과 같으므로 ①③⑤가 이 장면의 GPU 시간을 늘렸다는 증거는 없다. 이 장면에는 플립북·파티클·원경 메시 물체가 없어서, 새 기법이 실제로 그리는 것이 없다.
- 60 FPS(16.67 ms) 기준: MCP p50은 충족(16.41), 벽시계는 배경 부하 아래서 17.6 ms로 미충족이다. 같은 조건의 D5 대조 없이는 원인을 단정하지 않는다.

## 실사도 14항목 재채점

장면 데이터가 D5와 같고 ①③⑤가 이 장면에서 그리는 것이 없으므로 화면이 같다. 항목별 점수는 D5와 같다.

| 항목 | D5 | D6 | 근거 |
| --- | --- | --- | --- |
| 구도·실루엣 / 재질 디테일 / 식생 / 조명 / 접지 / 무결함 (각 2점) | 12 | 12 | 장면·렌더 입력이 D5와 같다 |
| 대기 | 1 | 1 | 산기슭 계곡 안개 띠가 여전히 없다 |
| **합계** | **13/14** | **13/14** | 변화 없음. "사진으로 착각할 만한가"도 아니오다 |

- 점수 변화가 없어 새 캡처 이미지는 만들지 않았다.
- ①플립북은 장면에 불·연기 카드가 없고(굴뚝 연기는 국소 안개 볼륨), ⑤반해상도 효과는 파티클이 없어 쓰이지 않는다. 이 장면에서 점수가 움직일 경로가 없다.

## 검증

- (e) 검증 오류 0, 레이어 로드 확인: `VK_LOADER_DEBUG=layer`로 헤드리스 1080p 240프레임을 돌렸다. 로더 로그에 `VK_LAYER_KHRONOS_validation` 삽입 줄이 있고 Validation/VUID 0줄, `validation_errors: 0`, `validation_layer_active: true`다.
- 엔진 코드를 바꾸지 않았으므로 회귀·Debug 시험은 다시 돌리지 않았다(변경은 문서와 측정 설정뿐).

## 재현

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-release
# 에셋 받기·B 카드 생성·가져오기·MCP 단계는 docs/experiments/cheap_fake_rendering/tools/prepare_path_d.ps1 와 LOG_D4 "파이프라인" 순서
. .\scripts\vulkan_env.ps1
python -P docs/experiments/cheap_fake_rendering/tools/mcp_bench.py docs/experiments/cheap_fake_rendering/steps/bench_pathd_d6.json --runs 3
powershell -ExecutionPolicy Bypass -File docs/experiments/prompt_to_scene/scene_d/tools/bench.ps1 -Runs 3 -Scene forest_cabin_d5.yun.scene.json
```
