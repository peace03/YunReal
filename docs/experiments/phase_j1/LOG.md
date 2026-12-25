# Phase J-1 — 가닥 머리카락: 그루밍과 컬

측정 환경: RTX 3070 Laptop 8 GB, Windows 11, 1920×1080, 릴리스 빌드, 헤드리스, 2026-12-26. 수치는 GPU가 비어 있을 때(사용률 0 %) 쟀습니다.

## 결론

캐릭터의 두피에서 6만~12만 가닥이 실제로 자라고, 컬은 레시피 숫자로 조절됩니다. 캡처를 직접 보고 판단하면 **머리카락은 진짜처럼 보입니다.** 근접 화면에서 가닥, 잔머리, 헤어라인, 빛이 비치는 가장자리가 구분됩니다. 코일리와 긴 웨이브의 근접이 가장 좋습니다. 짧은 머리는 결이 뭉쳐 가발처럼 보이는 구간이 있고, 긴 머리는 귀 위가 불룩합니다. 마네킹 얼굴에 눈과 피부 결이 없어 **사람 전체로는 아직 실사로 보이지 않습니다.** 머리카락은 움직이지 않습니다. 자세한 한계는 `IMPOSSIBLE.md`에 있습니다.

![전후](shots/j1_before_after.jpg)
![스타일](shots/j1_styles.jpg)
![근접](shots/j1_close.jpg)

## 1. 업스트림 확인

| | GroomLab | AnyHair |
|---|---|---|
| 저장소 | `thekesslereffect/groomlab` | `baitouwuya/any-hair` |
| 고정한 판 | v0.55.0 (`0f6bf2f3`) | v1.3.0 (`77e1a58f`) |
| 선언한 라이선스 | Apache-2.0 | Apache-2.0 |
| 확인 결과 | 일치. 본문이 표준 문구와 같고 NOTICE가 있음 | **본문이 표준과 다름** |

지시서와 다른 점:

- AnyHair의 `LICENSE`는 표준 Apache-2.0 문구가 아닙니다. 4(d)항, 6항 끝, 7항 끝, 9항을 바꿔 썼고 GitHub도 `NOASSERTION`으로 표시합니다. README와 매니페스트는 Apache-2.0이라고 선언하며, 허용 범위를 좁히는 조항은 찾지 못했습니다. 법률 검토는 아닙니다. 전문을 `THIRD_PARTY_LICENSES.md`에 그대로 실었습니다.
- AnyHair v1.3.0은 최신이 아닙니다(v1.4.1, v2.4.0이 있음). 지시한 판을 썼습니다.
- AnyHair는 **머리카락 메시를 가닥으로 바꾸는** 도구입니다. 가닥을 처음부터 만드는 솔버가 아닙니다. 그래서 두피 결 방향과 머리 표면에서 띄우는 방식만 가져왔고, 자라는 과정은 새로 만들었습니다.
- GroomLab은 지시서에 판이 없어 확인 시점의 태그를 골랐습니다. Blender 애드온(GPL-3.0 이상)과 샘플 에셋(CC BY 4.0)은 받지 않았습니다.
- `azakhary/humanoit`의 캐릭터·리그·DNA, SAFE-Hair, NeDO, 재배포 금지 텍스처는 받거나 쓰지 않았습니다. humanoit에서는 라이선스 문서만 읽었습니다. 약관 동의가 필요한 자료는 없었습니다.
- 새 빌드·런타임 의존성은 없습니다. 고쳐 옮긴 코드는 `hair_curl.*`(GroomLab)와 `hair_growth.cpp`(AnyHair) 두 곳입니다.

## 2. 만드는 과정 (`yr_animation`, CPU)

두피 영역(머리 관절 + 헤어라인 곡선) → 저불일치 모공 배치 → 몸의 부호 거리장 위에서 결을 따라 성장 → 타래 → 컬 → 잔머리 → 밀도·가시성 볼륨. 같은 캐릭터와 레시피는 스레드 수와 상관없이 같은 가닥을 냅니다.

| 레시피 | 가닥 | 점 | 평균 길이 | 평균 회전 | 몸 안의 점 | 생성 |
|---|---|---|---|---|---|---|
| `j1_short_textured` | 120,000 | 1.44 M | 4.0 cm | 0.7 | 0 % | 0.5~0.9 s |
| `j1_long_wavy` | 100,000 | 4.40 M | 37.0 cm | 3.4 | 0.010 % | 0.8~1.4 s |
| `j1_ringlets` | 110,000 | 5.94 M | 31.5 cm | 5.0 | 0.0004 % | 1.0~1.8 s |
| `j1_coily` | 60,000 | 6.00 M | 11.0 cm | 11.6 | 0 % | 0.9~1.3 s |

### 컬 조절

`curl.shape`(`none`·`helix`·`wave`), `radius_m`, `turns_per_m`, `by_clump`(타래째 말기), `weight`(제 무게로 늘어짐) 등입니다. 길이는 머리카락을 따라 재므로 컬이 셀수록 짧아 보입니다. 아래는 링렛 레시피에서 끔 / 9회전/m / 16회전/m입니다. 4회전/m는 평균 1.2회전이라 거의 곧게 보입니다.

![컬 조절](shots/j1_curl_control.jpg)

## 3. 렌더링 (`yr_render_skin`, GPU)

컴퓨트로 빛별 광학 두께와 가닥 점의 색을 구하고, 가닥을 카메라를 향한 띠로 그립니다. 산란은 Marschner(2003) 로브에 d'Eon(2011)의 거칠기, Chiang(2016)의 흡수, Zinke(2008) 이중 산란의 근사를 더했습니다. 반투명은 McGuire·Bavoil(2013) 가중 혼합입니다. 모두 공개 논문이며 Unreal 코드는 쓰지 않았습니다. 화면에서 가늘어지면 가닥 수를 줄이고 폭을 넓힙니다. 원근·직교·쿼터뷰 카메라에서 모두 그려집니다.

## 4. Character Conditioner 연결

`character.condition`에 `hair` 레시피 객체를 주면 리그가 끝난 캐릭터의 두피에 심어 검사하고, `<name>.hair.json`을 써서 `*.character.json`에 연결합니다. 장면에서는 `SkinnedCharacter.hair = "auto"`로 씁니다.

## 5. 비용 (1080p)

| 화면 | 머리 | 프레임 p50 | 머리카락 GPU | VRAM |
|---|---|---|---|---|
| 얼굴이 화면을 채움 | 없음 | 2.76 ms | 0 | 416 MB |
| | 짧은 머리 | 5.12 ms | 2.35 ms | 476 MB |
| | 긴 웨이브 | 9.87 ms | 7.08 ms | 507 MB |
| | 링렛 | 13.99 ms | 10.68 ms | 530 MB |
| | 코일리 | 8.11 ms | 5.11 ms | 522 MB |
| 전신 | 없음 | 2.63 ms | 0 | 416 MB |
| | 짧은 머리 | 3.62 ms | 0.87 ms | – |
| | 긴 웨이브 | 4.53 ms | 1.86 ms | – |
| | 링렛 | 5.53 ms | 2.74 ms | – |
| | 코일리 | 4.32 ms | 1.56 ms | – |

- 빈 배경에 캐릭터 한 명인 장면입니다. 그루밍 버퍼는 17.9 / 49.4 / 69.8 / 64.5 MB(짧은 / 긴 / 링렛 / 코일리)입니다.
- 매 프레임 CPU 작업은 드로 기록뿐입니다. 프레임당 힙 할당은 p50 1,278 → 1,523회입니다.
- 처음 켤 때 생성과 업로드로 0.6~3.3초 멈춥니다(`load_ms`).

## 6. 검증

- **꺼짐 = 0 px**: 수정 전(커밋 `ee07f69`) 플레이어와 다섯 장면을 비교했습니다(PBR 갤러리, 아레나, skyline42 d1d, 재봉 의복, 머리카락 장면에서 머리카락만 뺀 것). 리베이스 전 트리에서 다른 픽셀 0, 패스 목록·프레임당 힙 할당·VRAM이 같습니다. 비교 자체의 잡음도 0 px입니다.
- **Vulkan 검증 오류 0**: 네 스타일 × 카메라 3대, 컬 끔, 직교 카메라.
- **빌드**: 디버그 `/W4 /WX` 전체 빌드에서 우리 코드 경고 0(외부 라이브러리 경고만 있음).
- **디버그 테스트 1,213개**(리베이스한 트리): 통과 1,209, 건너뜀 4(Steam Audio 옵션 3, VFX 플립북 1), 실패 0. 지형 G-Buffer 시간 테스트도 통과했습니다. 리베이스 전 실행에서는 다른 작업과 겹쳐 시간 한도 테스트 3건이 실패했다가(#965 지형 G-Buffer, #980 스트리밍 커밋, #1042 충돌음 1.35 ms/기준 1.0 ms) 단독 재실행에서 모두 통과했습니다. 그 뒤 `5cd4889`(스킬 문서·CLI 템플릿) 위로 한 번 더 리베이스하고는 관련 테스트 88건만 다시 돌려 모두 통과했습니다.
- **라이선스·SBOM**: `check_packs.py` 0건, `check_third_party_licenses.py` 통과. AI SBOM(`packs/packs.json`)에 고쳐 옮긴 소스를 적는 `source_components`를 새로 만들었고, 게이트가 라이선스·커밋·저작권 고지·파일 머리말을 검사합니다(누락하면 실패).
- **성능 게이트(경로 D 공식 에셋)**: 통과. 에셋 163개를 잠금 파일의 SHA-256과 대조한 뒤 GPU 락을 잡고 3회씩 쟀습니다. 머리카락은 꺼진 상태입니다.

| 케이스 | p50 | p99 | p99/p50 (한도 1.8) |
|---|---|---|---|
| `pathd_d12_player` | 8.67 ms (한도 15) | 9.87 ms | 1.14 |
| `pathd_d12_review_cam` | 8.70 ms | 10.07 ms | 1.16 |
| `ms1_coast_player` | 4.37 ms | 5.44 ms | 1.24 |
| `ms1_canyon_player` | 1.95 ms | 3.00 ms | 1.54 |
| `ms1_meadow_player` | 2.55 ms | 3.86 ms | 1.51 |

  이 표는 측정하는 동안 다른 빌드·테스트 프로세스가 없었던 회차입니다. 앞서 다른 워커의 컴파일과 겹친 회차에서는 p99/p50이 최대 4.40까지 튀어 FAIL이 나왔고, 그 회차는 프로세스 기록을 근거로 버렸습니다.

## 7. 해 보기

```text
yunreal_player --mcp --scene samples/skyline42/skyline42_j1_hair.yun.scene.json
character.drive {"hair": "hair/j1_ringlets.hair.json"}     // "" = 끔, "auto" = Conditioner가 만든 것
```

```powershell
. .\scripts\vulkan_env.ps1
$exe = "build/windows-msvc-release/apps/yunreal_player/yunreal_player.exe"
python -P docs/experiments/phase_j1/tools/j1.py shots --exe $exe --out out --hair hair/j1_ringlets.hair.json --set curl.turns_per_m=9
python -P docs/experiments/phase_j1/tools/j1.py perf  --exe $exe --hair ",hair/j1_long_wavy.hair.json" --cams CamQuarter,CamBody --width 1920 --height 1080
python -P docs/experiments/phase_j1/tools/j1.py zero  --exe $exe --base <수정 전 플레이어>
```

전체 캡처: `%LOCALAPPDATA%\YunReal\phase_j1_shots\` (오너가 삭제를 승인할 때까지 보관).
