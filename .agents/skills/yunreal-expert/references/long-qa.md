# 장기 품질 게이트 (v2, `tools/long_qa/`)

정지 화면 리뷰(`yunreal-quality-loop`의 `scripts/quality_gate.py`)를 통과한 장면을 **60초 동안 실제로 굴려** 네 축을 판정하는 회귀 게이트다. 이동·상호작용·충돌·저장/로드·카메라 회전을 시나리오대로 재생한다. 렌더·물리·애니메이션·상호작용·저장 코드를 바꿨거나 AI가 만든 장면을 넘기기 전에 돌린다.

## 실행 명령

```powershell
. .\scripts\vulkan_env.ps1                                   # release 플레이어 필요
python -P tools/long_qa/run.py --self-test                    # 판정 로직만, GPU 없이
python -P tools/long_qa/run.py --scenario tools/long_qa/scenarios/upsilon_core.json --out build/long_qa/up
python -P tools/long_qa/run.py --scenario <시나리오> --matrix --clean-runs 5   # 결함 주입 검출 + 오탐률
python -P tools/long_qa/report.py --matrix <out>/matrix.json --run up=<out>/clean1/gate.json --out <dir>
```

종료 코드: `0` 통과 / `1` 실패 / `2` 실행 불가. 결과 `<out>/gate.json`(검사별 행, 프레임 지표, 물리 추이). 한 검사라도 실패하면 그 축과 게이트가 실패한다.

## 4개 판정 축

| 축 | 판정 |
| :--- | :--- |
| `visual` | 관찰 카메라를 0 / 30 / 60 s에 캡처: 검은 프레임·하이라이트 클리핑·죽은 타일·마젠타·잡음 타일, 정적 시점은 0 s와 블록 차이, Vulkan 검증 오류 0 |
| `consistency` | 카메라를 돌렸다 되돌린 뒤와 `scene.save_delta`→`load_delta` 뒤의 배치·방향·상호작용 값(+`status_fields`)·화면이 같음 |
| `physics` | 60 s 연속 표본: NaN, 속도 폭주, 바닥 터널링, 경계 이탈 0 |
| `action` | 각 입력의 의도한 결과(이동 거리·yaw·문/밸브 값·이벤트)만 일어남(다른 동적 바디는 그대로) |

## 시나리오 작성 규칙

- 새 장면은 `tools/long_qa/scenarios/*.json`을 복사해 만든다.
- 입력 `do`: `keys`(재생 키, `samples/upsilon/scripts/fp_interact.ts`의 `r`/`f` 피치 포함) · `interact`(`interact.input`) · `drive`(`character.drive`) · `look`(`camera.look`) · `tool` · `rotate_return` · `save` · `load` · `wait`.
- `SkinnedCharacter`·`CameraDirector` 장면은 `"render_tick": true`가 필요하다(프레임을 렌더해야 움직인다).
- 결함은 `faults`에 `axis`(실패해야 하는 축)와 함께 적는다.
- 실패가 진짜 결함인지 시나리오 기대값 오류인지 캡처와 `gate.json`으로 먼저 확인하고, 기대값을 느슨하게 해서 덮지 않는다. 한계: `docs/experiments/phase_i5/IMPOSSIBLE.md`.
