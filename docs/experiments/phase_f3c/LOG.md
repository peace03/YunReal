# Phase F3-B 후속 — BGM 고품질 A/B 재샘플링 (항목 232)

- 장비: AMD Ryzen 7 5800H 노트북, RTX 3070 Laptop 8GB (Vulkan). 2026-12-22.
- 런타임: acestep.cpp `ed53caf`(항목 230과 같음). LM 후보에만 `ace-lm` 타깃을 추가로 빌드했다.
- 산출물(저장소 미포함): `%LOCALAPPDATA%\YunReal\phase_f3_shots\bgm_hq_ab\`. 항목 230의 `bgm\`은 그대로다.
- 생성 전 GPU에 다른 추론·렌더 프로세스가 없음을 확인했다(기준 438~458 MiB). 생성은 한 번에 하나씩 했다.

## 1. 기존(항목 230) 설정

DiT `acestep-v15-turbo` Q8_0, 8스텝, guidance 1.0(turbo는 CFG 미사용), shift 3.0, euler, LM 없음, VAE BF16(타일 256), 텍스트 인코더 Qwen3-Embedding-0.6B Q8_0.
같은 프롬프트·시드로 다시 생성한 결과는 기존 WAV와 SHA-256이 같았다. 따라서 아래 차이는 바꾼 설정에서만 온다.

## 2. 라이선스 (다운로드 전 확인)

| 가중치 | 원 모델카드 | GGUF |
|---|---|---|
| SFT 2B | `ACE-Music/acestep-v15-sft` `license: mit` | `Serveurperso/ACE-Step-1.5-GGUF` `666ac70` (MIT) |
| XL SFT 4B | `ACE-Music/acestep-v15-xl-sft` `license: mit` | 같음 |
| 5Hz LM 4B | `ACE-Music/acestep-5Hz-lm-4B` `license: mit` | 같음 |

게이트(약관 동의)는 없었고 토큰은 쓰지 않았다. 받은 세 파일은 SHA-256이 저장소 LFS 값과 일치했다.

## 3. 설정 비교

| 설정 | DiT | 스텝 / CFG / shift | LM | 생성 시간(곡당) | VRAM 피크 | 8GB | 채택 |
|---|---|---|---|---|---|---|---|
| 기존 | turbo 2B Q8_0 | 8 / 1.0 / 3.0 | 없음 | 9~16 s | 2.4 GB | O | 기본값 유지 |
| 후보 A | SFT 2B BF16 | 50 / 7.0 / 3.0 | 없음 | 21 s | 3.7 GB | O | 미채택 |
| 후보 B | **XL SFT 4B Q8_0** | 50 / 7.0 / 3.0 | 없음 | 33~35 s | 5.0 GB | O | **`--quality hq`** |
| 후보 C | XL SFT 4B Q8_0 | 50 / 7.0 / 3.0 | 4B Q8_0 | 45~46 s | 7.2 GB | O(여유 약 1GB) | 미채택 |
| B+선율 유지 | 후보 B + `cover-nofsq` | 같음, strength 0.5 | 없음 | 53~54 s | 5.0 GB | O | `--source` |

- guidance 7.0은 공식 `INFERENCE.md`의 base/SFT 기본값, shift 3.0은 같은 문서의 고품질 예시 값이다. 값을 바꿔 가며 훑지는 않았다.
- 후보 B를 채택한 이유는 **음질 우위가 아니라** 8GB 여유(약 3GB), LLM 없는 구성 유지, 루프 양 끝이 안정적이었기 때문이다. 청감 판정은 하지 않았다.
- 후보 C는 `battle_drive` 양 끝이 중앙값보다 14/23 dB 낮아(페이드) 루프로 쓰기 어려웠고, `forest_calm`은 좌우 균형이 -3.2 dB였다.
- 시험하지 않은 것: XL BF16(9.3GB라 8GB에 안 들어감), XL Q6_K, sftturbo50, base, `dpm3m`·`sde` 솔버.

## 4. 프롬프트

원문(항목 230, BPM·조성·시드 동일):

- forest_calm (90, D major, seed 1): `calm forest exploration theme, soft strings, warm pads, gentle harp, ambient video game music`
- battle_drive (140, E minor, seed 7): `energetic battle theme, driving taiko drums, staccato strings, brass, video game music`

보강은 원문 뒤에 덧붙이기만 했다.

- forest_calm: `, live chamber strings, acoustic concert harp, real acoustic instruments, natural room acoustics, detailed transients, rich harmonics, wide dynamic range, hi-fi studio recording`
- battle_drive: `, live acoustic orchestra, real taiko ensemble, live brass section, natural concert hall acoustics, detailed transients, rich harmonics, wide dynamic range, hi-fi studio recording`

## 5. 차이가 어디서 왔는가 (8~20 kHz 에너지 비중 dB / 선율 유사도)

선율 유사도는 기존 turbo 곡과의 크로마그램 상관이다(1 = 같음, 0 = 무관). 대략적인 지표다.

| | turbo·원문 | turbo·보강 | XL SFT·원문 | XL SFT·보강(HQ raw) |
|---|---|---|---|---|
| forest_calm | -51.6 / 1.00 | -60.0 / 0.83 | -34.6 / -0.15 | -33.3 / -0.10 |
| battle_drive | -28.0 / 1.00 | -40.9 / 0.56 | -26.2 / -0.01 | -30.2 / 0.01 |

- **프롬프트만 바꾸면** turbo에서는 8~20 kHz가 8~13 dB 줄었다. "hi-fi" 문구가 고역을 늘린다는 근거는 없다. XL SFT에서는 곡마다 방향이 달랐다(+1 / -4 dB).
- **모델만 바꾸면** forest_calm의 8~20 kHz가 17 dB 늘었고, battle_drive는 2 dB 늘었다.
- **모델을 바꾸면 선율이 완전히 달라진다.** 같은 시드여도 다른 곡이다. HQ raw는 "같은 곡의 고음질판"이 아니다.
- **선율 유지(`cover-nofsq`)** 는 유사도 0.53(forest)·0.64(battle)로 일부만 따라간다. 파일: `extra\*_xlsft_keepmelody.wav`.

## 6. 마스터링 (같은 음원에 적용 전/후)

`--master`: DC 제거, 30 Hz 하이패스, 9 kHz +2 dB 하이셸프, 좌우 RMS 균형(최대 ±1.5 dB), -16 LUFS 게인, 4배 오버샘플 트루 피크 리미터(-1 dBTP). 루프를 원형으로 처리해 이음매를 유지한다. 리버브·압축·스테레오 확장은 없다. 음원당 후처리 약 15 s(순수 파이썬).

| 음원 | LUFS | 트루 피크 dBTP(scipy) | 8~20 kHz | 좌우 균형 dB |
|---|---|---|---|---|
| forest HQ raw → master | -16.0 → -16.0 | -2.5 → -2.2 | -33.3 → -32.1 | 0.6 → 0.0 |
| battle HQ raw → master | -18.3 → -16.05 | -1.5 → -1.1 | -30.2 → -28.9 | -0.2 → 0.0 |
| forest turbo → master | -19.7 → -16.1 | -1.5 → -1.1 | -51.6 → -49.4 | -0.4 → 0.2 |
| battle turbo → master | -16.0 → -16.0 | -3.5 → -1.6 | -28.0 → -26.5 | -0.3 → 0.0 |

마스터링이 만든 고역 차이는 1~2 dB로, 모델 차이(forest 17 dB)보다 훨씬 작다. raw 파일은 피크 상한 때문에 LUFS가 낮은 곡이 있으므로, **청취 비교는 `_master` 파일끼리** 하는 것이 공정하다(`turbo_oldprompt_master`, `hq_master`, `xlsft_keepmelody_master`).

## 7. 막혔던 점

1. XL SFT의 첫 시도는 모델의 페이드인·아웃트로가 루프에 들어가 `battle_drive` 양 끝이 약 -47 dBFS였다. 이음매 양쪽이 똑같이 조용해 WAV 게이트는 잡지 못한다. `hq` 프리셋만 앞 여유 2→4 s, 뒤 여유 4→10 s로 늘렸다(turbo 기본 동작은 그대로).
2. `cover-nofsq`는 결과 길이가 원본 길이라, 29 s 루프를 그대로 넣으면 루프를 자를 수 없었다. 원본 루프를 위상을 맞춰 이어 붙여 넣는다(`tile_loop`).

## 8. 재현

```
python -P scripts/yunreal.py setup --packs pack:bgm --with-optional
python -P scripts/bgm_gen.py --build
python -P scripts/bgm_gen.py --quality hq --master --prompt "..." --bpm 90 --key "D major" --seed 1 --out <경로>.wav
python -P scripts/bgm_gen.py --quality hq --source <기존.wav> --prompt "..." --bpm 90 --out <경로>.wav
```

실험 스크립트 원본은 `results/run.py`(SFT·LM 가중치를 따로 받은 임시 폴더 `dl\`이 필요), `results/an.py`(numpy·scipy·matplotlib 필요), 수치는 `results/runs.json`·`results/metrics.json`.

## 9. 검증

- 디버그 빌드(`YR_ENABLE_AUDIO_GEN=ON`)와 시험: 1025개 중 실패 0, Kokoro 2건은 모델이 없어 skip.
- 엔진 `audio.verify_wav`(`loop:true`): `bgm_hq_ab`의 WAV 22개 모두 pass, 트루 피크 -1.09 dBTP 이하([`results/gate_results.json`](results/gate_results.json)). 이 게이트는 양 끝이 함께 작아지는 페이드를 잡지 못한다(7절 1).
- `bgm_gen.py --self-test`(마스터링·`tile_loop` 검사 추가), `check_packs.py`, `yunreal setup --self-test` 통과.
- CLI `--quality hq --master`의 출력이 `forest_calm_hq_master.wav`와 SHA-256까지 같았다.

## 10. 기본값 채택 (항목 233)

오너 결정으로 `hq`(XL SFT 4B)를 `bgm_gen.py`의 기본 품질로 바꿨다. `--quality turbo`는 빠른 선택으로 남는다. 위 3절의 "기본값 유지"와 8절의 `--with-optional`은 이전 상태의 기록이다.

- 팩 `pack:bgm`: XL SFT DiT를 필수 파일로 바꿨다. 3671.1 MB → 8976.9 MB.
- 확인: 빈 캐시에서 `setup --packs bgm`(259.9 s) → `--verify` → `--build` → 기본 생성(35.3 s, 5039 MiB)·`--quality turbo` 생성(12.2 s, 2404 MiB) → `--clean-cache bgm`(9542.6 MB 삭제). turbo 출력의 SHA-256은 이전 기본 출력과 같았다.
