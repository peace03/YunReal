# pack:body — MHR 파라메트릭 신체

Meta의 Momentum Human Rig(MHR) v1.2.2로 키·체격·비율이 다른 사람 몸을 만들어 Character Conditioner에 넣습니다. 코드와 모델 데이터 모두 **Apache-2.0**이고 약관 동의나 로그인이 필요 없습니다. 오프라인 제작 전용이며, 게임에는 완성된 캐릭터만 들어갑니다. NumPy만 씁니다.

```powershell
python scripts/yunreal.py setup --packs body      # 32.4 MB, 로컬 모델 캐시
python -P packs/body/tools/mhr_body.py make --out build/me/tall --preset tall_slim
python -P packs/body/tools/mhr_body.py make --out build/me/kim --height 1.72 --build 0.4 --legs 1.03 --waist 0.86
python -P packs/body/tools/mhr_body.py make --out build/me/x --measurements x.body_measurements.json
```

| 조절 | 뜻 |
|---|---|
| `--preset` | `average`, `tall_slim`, `athletic`, `curvy`, `short_heavy` |
| `--height` | 키(m). 나머지 치수도 비례해서 바뀝니다(머리와 목 제외) |
| `--build` | 체격. -1 마름, 0 평균, 1 무거움 |
| `--legs` `--arms` `--shoulders` | 평균 비율에 대한 배수(1 = 평균) |
| `--shoulder-width` `--chest` `--waist` `--hip` `--arm-length` `--inseam` `--neck` | 치수를 직접 지정(m) |
| `--uv` | 공용 UV를 넣습니다(Phase J-2b). 모든 체형이 같은 배치를 씁니다 |
| `--correctives` | MHR 자세 보정을 `<이름>.correctives.bin`으로 구워 넣습니다(Phase J-2b, LOD 1에서 18 MB) |

- 출력은 `<이름>.source.json`과 `<이름>.body_measurements.json`(`schemas/yun.body_measurements.schema.json`)입니다. 치수는 요청값이 아니라 **완성된 몸을 다시 잰 값**입니다.
- 모델이 닿을 수 없는 치수면 경고하고 종료 코드 3으로 끝납니다(`--tolerance-cm`, 기본 1 cm). 파일은 남습니다.
- 처음 한 번은 압축을 푸느라 약 15초 걸리고, 그다음부터는 캐시를 씁니다.

## 엔진에 넣기

장면이 열린 상태에서 MCP `character.condition`을 부릅니다.

```text
character.condition {"source_path":"tall.source.json", "output_dir":"characters",
  "retarget":[{"source_path":"characters/skyline_android.glb", "clips":["walk","reach"]}]}
```

- 관절 이름은 엔진 표준(`Root`, `pelvis`, `spine_01`~`03`, `upperarm_l` …)이고 `jaw`, `eye_l`, `eye_r`와 손가락이 있습니다.
- 치수가 있는 소스는 `target_height_m`을 생략하면 제 키를 유지합니다.
- `retarget`은 다른 캐릭터의 클립을 이 몸의 다리 길이에 맞추고 발목 IK로 발을 고정해 `rt_<클립>`으로 넣습니다. 관절 이름이 다르면 `joint_map`에 `[원본, 대상]` 쌍을 적습니다.

## 자세 보정과 UV (Phase J-2b)

```text
python -P packs/body/tools/mhr_body.py make --out build/me/tall --preset tall_slim --uv --correctives
character.condition {"source_path":"tall.source.json", "output_dir":"characters", "twists_per_bone":3}
character.drive {"pose_correctives":1, "joint_limits":true, "self_collision":true}
```

- 세 옵션 모두 기본값은 꺼짐입니다. 자세 보정은 한 명에 CPU 약 0.6 ms가 들고 가까운 캐릭터에만 적용됩니다.
- UV 배치는 `data/mhr_lod1_uv.txt`에 들어 있어 Blender가 필요 없습니다. 검사는 `python -P packs/body/tools/mhr_uv.py check --lod 1`, 다시 펴려면 Blender와 `mhr_uv.py unwrap`을 씁니다.
- 수치와 한계: `docs/experiments/phase_j2b/`.

## 배포할 때

완성된 캐릭터는 MHR 데이터의 파생물입니다. `THIRD_PARTY_LICENSES.md`의 `facebookresearch/MHR` 절(저작권 고지, 라이선스 전문, 변경 사실)을 함께 넣으십시오. 모델 데이터와 파생 메시, 보정 파일은 이 저장소에 커밋하지 않습니다. 예외는 UV 좌표만 든 `data/mhr_lod1_uv.txt`입니다.

시험: `python -P packs/body/tools/test_mhr_body.py`. 결과와 한계: `docs/experiments/phase_j2/`.
