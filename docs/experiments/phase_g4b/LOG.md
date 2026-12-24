# Phase G4-b: Vulkan GPU 크래시 진단과 미니덤프

## 쓰는 법

기본은 꺼짐입니다. 환경 변수로 모든 앱(플레이어·에디터·CLI·시험)에서 켭니다.

| 설정 | 효과 |
|---|---|
| `YR_GPU_DIAG=1` (또는 `markers`) | 출시용: 명령 마커, `VK_EXT_device_fault`, 주소 바인딩 보고, 번들, 미니덤프 |
| `YR_GPU_DIAG=cdl` | 개발·QA: 위 내용에 LunarG `VK_LAYER_LUNARG_crash_diagnostic` 추가(`scripts/vulkan_env.ps1` 필요) |
| `YR_CRASH_DIR=<폴더>` | 번들 위치(기본 `%LOCALAPPDATA%\YunReal\crash`). 이것만 설정하면 CPU 크래시 미니덤프만 켜집니다 |
| `RhiDeviceDesc::gpu_diagnostics`, `crash_dir` | 코드에서 같은 설정 |
| `VK_LUNARG_CRASH_DIAGNOSTIC_WATCHDOG_TIMEOUT_MS` | CDL 감시 시간(기본 30000 ms) |

```powershell
$env:YR_GPU_DIAG = "1"
build\windows-msvc-release\apps\yunreal_player\yunreal_player.exe --scene <장면>
```

번들 `<폴더>\bundles\<시각>-<pid>-gpu-lost\`(CPU 크래시는 `-cpu-crash`)의 내용:

- `gpu_report.txt`: 결함 주소와 읽기·쓰기 종류, 주소 바인딩 이력과 use-after-free 판정, 끝나지 않은 명령과 셰이더
- `shader_<해시>.spv`: 끝나지 않은 명령의 SPIR-V
- `*.dmp`: Crashpad 미니덤프(flight recorder가 사용자 스트림 `0x59520001`에 텍스트로 들어 있음)
- `flight_recorder.txt`: 최근 1024줄(명령 라벨과 엔진 로그)
- `device_fault_vendor.bin`: 드라이버가 주는 벤더 크래시 덤프(NVIDIA 형식, 엔진은 해석하지 않음)
- `layer\`: CDL 모드의 `cdl_dump.yaml`과 셰이더

아무것도 업로드하지 않습니다. Crashpad는 URL 없이 시작하고 데이터베이스 업로드를 끕니다. 번들의 모든 파일에서 사용자 이름·PC 이름(UTF-8, UTF-16LE)을 같은 길이의 `_`로 덮습니다.

## 구성

- `engine/crash`(Layer 0, `yr_core`만 의존): flight recorder, 이름 제거, 번들, `yr_crash_handler.exe`(Crashpad 핸들러가 끝난 뒤 새 덤프를 번들로 옮기고 지움)
- `engine/rhi/src/rhi_gpu_diag_vk.cpp`: `VK_AMD_buffer_marker`, `VK_NV_device_diagnostic_checkpoints`, `VK_AMD_device_coherent_memory`(있을 때), `VK_EXT_device_address_binding_report`, CDL 설정
- 꺼진 상태에서 추가되는 일은 명령마다 null 검사 하나입니다. 확장·기능·레이어를 켜지 않습니다.
- 마커 라벨은 종류·패스·파이프라인마다 한 번만 만들고, 명령에는 번호와 인자 세 개만 남깁니다.
- `scripts/package.ps1`이 `yr_crash_handler.exe`를 게임 exe 옆에 복사합니다.

## 시험

`tests/unit/crash`. 일반 시험은 `ctest`에 포함됩니다.

- 링 버퍼·이름 제거
- 실제 접근 위반으로 죽는 자식 프로세스 → 번들의 `.dmp`, flight recorder 문자열, 사용자 이름 없음
- 마커 모드 compute: 결과 정확, 검증 오류 0, 번들 없음

GPU 주입 시험은 숨김 태그이고 `YR_CRASH_INJECT=1`이 없으면 건너뜁니다. **드라이버가 리셋되므로 필요할 때만, 1분에 여러 번 돌리지 마십시오**(Windows TDR 한도).

```powershell
. .\scripts\vulkan_env.ps1; $env:YR_CRASH_INJECT = "1"; $env:YR_CRASH_DIR = "$env:TEMP\g4b"
build\windows-msvc-debug\tests\unit\crash\yr_crash_tests.exe "[.gpuuaf]"
build\windows-msvc-debug\tests\unit\crash\yr_crash_tests.exe "[.gpuhang]"   # $env:YR_GPU_DIAG="cdl"이면 CDL 경로
```

행 셰이더는 2^32회 원자 연산이라 Windows 2초 제한보다 훨씬 길지만 무한 루프는 아닙니다.

## 주입 결과 (RTX 3070 Laptop, 드라이버 621.47, SDK 1.4.363.1)

| 시험 | 결과 |
|---|---|
| use-after-free(해제한 512 MiB 버퍼에 GPU 포인터 쓰기) | `write_invalid 0x280a00000`(정밀도 4 KiB), 해제된 `FreedVictimBuffer` 범위, `USE-AFTER-FREE`, 끝나지 않은 dispatch와 SPIR-V |
| GPU 행(마커 모드) | 약 2초 뒤 device lost. 끝나지 않은 `InjectedHang` dispatch 1개, NV 체크포인트 일치, SPIR-V, 덤프 |
| GPU 행(CDL, 감시 1000 ms) | 1.3초에 감시 동작, `cdl_dump.yaml`에 `vkCmdDispatch INCOMPLETE`와 라벨, 셰이더 덤프 |

그림: [`shots/g4b_uaf_report.jpg`](shots/g4b_uaf_report.jpg), [`shots/g4b_hang_report.jpg`](shots/g4b_hang_report.jpg), [`shots/g4b_cdl_dump.jpg`](shots/g4b_cdl_dump.jpg). 실제 번들 원본은 `%LOCALAPPDATA%\YunReal\phase_g4_shots\g4b_{uaf,hang,cdl}\`에 있습니다.

## 업스트림 확인 결과와 차이

- `VK_EXT_device_fault`: 이 드라이버는 revision 2와 `VK_KHR_device_fault` revision 1을 함께 노출합니다. 작업 명세대로 EXT를 씁니다.
- `VK_EXT_device_address_binding_report` revision 1, `VK_AMD_buffer_marker` 1, `VK_NV_device_diagnostic_checkpoints` 2 확인. `VK_AMD_device_coherent_memory`는 NVIDIA에 없어 host-coherent 메모리를 씁니다.
- CDL(SDK 1.4.363.1, manifest의 `api_version` 1.4.360): manifest가 적은 환경 변수 `CDL_OUTPUT_PATH`·`CDL_WATCHDOG_TIMEOUT_MS`를 **읽지 않았습니다**(감시 30000 ms, 출력 `~/cdl`). `VK_LUNARG_CRASH_DIAGNOSTIC_*`는 동작해 이 이름을 씁니다.
- Crashpad: Sentry Native 0.17.8(2026-12-10)이 고정한 `getsentry/crashpad@b4466c07`을 직접 빌드합니다. Sentry SDK는 업로드·이벤트 계층이 필요 없어 넣지 않았습니다.
- CVE: 작업 명세에 특정 CVE 주장은 없었습니다. `getsentry/crashpad`와 `LunarG/CrashDiagnosticLayer`의 GitHub 보안 권고는 0건으로 조회했습니다(2026-12-24, 다른 CVE 데이터베이스는 보지 않음).
- 라이선스: crashpad Apache-2.0, mini_chromium BSD-3, zlib, mpack MIT, getopt 퍼블릭 도메인. `THIRD_PARTY_LICENSES.md`에 전문을 넣었습니다.

## 검증

`origin/main` `215d919`(G4-a, G4-c 포함) 위로 리베이스한 트리에서 쟀습니다.

| 항목 | 결과 |
|---|---|
| debug 전체 시험 | 1134개 중 1133개 통과. 실패 1개는 기존에 알려진 지형 G-Buffer 2.0 ms 예산. `sdk/ts`에 `npm ci` 후 실행 |
| 빌드 | debug·release 모두 `/W4 /WX` 경고 0(서드파티 제외) |
| `perf_gate` pathd_ms1, 꺼짐, 3회([`perf_gate_off.txt`](results/perf_gate_off.txt)) | 정식 경로 D 에셋(73개 참조, 빠진 것은 `$schema` 경로뿐)으로 5개 장면 **PASS**. 경로 D p50 13.19 / 13.28 ms(≤ 15.0), 검증 오류 0 |
| `perf_gate` 마커 모드, 1회([`perf_gate_markers.txt`](results/perf_gate_markers.txt)) | 5개 장면 **PASS**. 경로 D p50 13.31 / 13.32 ms, 프레임당 힙 할당 p99는 꺼짐과 같은 수준(5,572 안팎) |
| 픽셀 `skyline42_d1d`(1080p `lit`, 48프레임, 기준 `215d919` 플레이어) | 기준·꺼짐·마커가 모두 **0픽셀** |
| 픽셀 `forest_cabin_d12` | **0픽셀 판정 불가**: 같은 `origin/main` 플레이어를 6번 돌려도 5가지 다른 그림이 나옵니다. 기준↔꺼짐·마커 차이는 37~63픽셀, 최대 1/255로 같은 크기의 흔들림입니다(기준 두 번 0, 새 빌드 꺼짐 두 번 3픽셀인 회차도 있음) |
| Vulkan 검증 오류 | 0(마커 모드, CDL 모드 포함) |

측정 중 겪은 문제:

- 처음 `perf_gate`와 마커 비용은 경로 D 에셋이 빠진 채(폴백 구체, p50 약 7 ms) 쟀습니다. G4-a 로그가 지적한 것과 같은 함정이라 에셋을 다시 만들어 전부 다시 쟀고, 앞의 값은 버렸습니다.
- 마커 모드의 첫 구현은 draw마다 라벨 문자열을 만들어 힙 할당이 14,265개(예산 9,000)였습니다. 파이프라인·패스별로 라벨을 한 번만 만들도록 고쳤습니다.
- 다른 워커의 링크·시험이 CPU 99%를 쓰던 때의 `perf_gate`는 p99/p50 초과와 최대 3.7초 프레임이 나와 버렸습니다.
- 주입 그림 중 행·CDL 것은 라벨 캐시 수정 전 보고서입니다(`args=`가 라벨 가운데에 있음). use-after-free는 최종 코드로 다시 만들었고, 행 주입은 최종 코드에서 다시 돌리지 않았습니다.
