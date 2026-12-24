# Phase G4-a — VFS `.pak` 패키징 및 이중 압축 해제 경로 (`engine/vfs`) (2026-12-24)

RTX 3070 Laptop 8 GB (드라이버 `621.47`), Windows 11, Vulkan SDK `1.4.363.1`.
원시 측정 결과는 [`results/g4a_benchmark_summary.json`](results/g4a_benchmark_summary.json) · [`results/perf_gate.txt`](results/perf_gate.txt), 재현 도구는 [`tools/run_g4a_bench.py`](tools/run_g4a_bench.py), 대표 그림 4장은 [`shots/`](shots/)에 있습니다.

## 1. 구현 요약

- **새 Layer 2 모듈 `engine/vfs` (`yr::vfs`)**:
  - 바이너리 `.pak` 컨테이너(`YPAK` v1, 128 B 고정 헤더 + 64 B 정렬 페이로드 + JSON 매니페스트 + Ed25519 서명).
  - **마운트 우선순위 `Patch > Dlc > Base`**(`PakVfs`, 마운트 순서와 무관하게 계층·서브 우선순위·최신 마운트 순으로 결정적 해소).
  - **의존성 그래프(DAG) 에셋 쿠킹**(`build_asset_dependency_graph`, `cook_pak`): `.yun.scene.json` → `.gltf`/`.glb` → `.bin`·텍스처(`.dds`/`.png`)·지형(`.r16`/`.yun.vt`)·스크립트·오디오를 전이 탐색해 중복 제거·위상 정렬 후 자산 유형·크기에 따라 코덱 자동 선택(대용량 GPU 에셋 ≥ 16 KiB → GDeflate, CPU/일반 에셋 → Zstd 1.6.0).
  - **서명 매니페스트 무결성 검증**: Monocypher 4.0.3 기반 **Ed25519** 매니페스트 서명(`header[0..64) || manifest_bytes`)과 엔트리별 **BLAKE2b-256** 압축/비압축 다이제스트로 변조·미서명·타 키·트레일링 바이트 `.pak`을 즉시 차단. 개인 서명 키는 저장소에 커밋하지 않음.
  - **CPU/일반 경로**: `Zstd 1.6.0` (BSD-3-Clause 선택, 프레임 xxHash64 체크섬 활성화).
  - **GPU 대용량 경로(BC7·메시·지형)**: **GDeflate 1.0** (64 KiB 독립 타일, 타일당 32 병렬 비트스트림, DirectStorage `TileStream` 포맷).
    1. **하드웨어 경로**: `VK_NV_memory_decompression` (`vkCmdDecompressMemoryNV`, `engine/rhi`의 `IRhiCommandList::decompress_memory_gdeflate`).
    2. **벤더 중립 컴퓨트 폴백**: [`shaders/vfs/gdeflate_decompress.slang`](../../../shaders/vfs/gdeflate_decompress.slang) — 순수 32비트 `BitReader` + `groupshared` 연산(`shaderInt64`·벤더별 wave intrinsic 미사용), 소형·대형 에셋 타일을 **압축 크기 내림차순(LPT)** 정렬해 **단일 컴퓨트 디스패치(`dispatch(tileCount, 1, 1)`)**로 일괄 해제.
  - **CLI 및 런타임 연동**: `yunreal_cli pak <keygen|cook|verify|inspect|bench>`, `EngineRuntime::mount_pak` / `load_scene_from_pak` (기본 비활성 → 0 픽셀 차이·0 프레임 비용).

## 2. 요청한 버전·확장·CVE 업스트림 대조 검증

| 요청 항목 | 업스트림 실측 확인 | 구현 반영 |
| :--- | :--- | :--- |
| Zstd >= 1.6.0 (BSD) & `CVE-2026-124851` | **사실 확인 완료.** `facebook/zstd` 태그 `v1.6.0`(커밋 `916e8e70b33317d469a41ee837e47317807815c8`, 2026-11-23 출시) 릴리스 노트에서 `CVE-2026-124851`(v1.5.1–v1.5.7 스트리밍 압축 해제 시 링 버퍼 랩 이후 만료 히스토리 미무효화로 최대 64 KiB 내부 버퍼 노출, PR #5023) 수정 확인. 이중 라이선스(BSD-3-Clause / GPLv2) 중 BSD-3-Clause 선택. | [`cmake/CheckZstdVersion.cmake`](../../../cmake/CheckZstdVersion.cmake)에서 `zstd.h` 버전을 파싱해 `< 1.6.0`이면 CMake `FATAL_ERROR`로 거부 + `static_assert(ZSTD_VERSION_NUMBER >= 10600)`. 자동 시험에서 `1.5.7` 거부·`1.6.0` 통과 확인. |
| `VK_NV_memory_decompression` | **지원 확인.** RTX 3070 Laptop(드라이버 `621.47`, Vulkan SDK `1.4.363.1`)에서 `VK_NV_memory_decompression` (rev 1), `VK_MEMORY_DECOMPRESSION_METHOD_GDEFLATE_1_0_BIT_NV`, `maxDecompressionIndirectCount = 2147483647` 노출. **추가 발견**: 동일 환경에서 크로스 벤더 확장 **`VK_EXT_memory_decompression` (rev 1)** 도 함께 노출됨. | `engine/rhi`가 `VK_NV_memory_decompression`을 활성화해 하드웨어 경로를 제공하고, `DeviceCapabilities::memory_decompression_ext_available`로 `EXT` 가용 여부도 함께 보고. |
| GDeflate 1.0 코덱 & 컴퓨트 셰이더 | `NVIDIA/libdeflate` 커밋 `8ba9502`(MIT + Apache-2.0)와 `microsoft/DirectStorage` `GDeflate.hlsl` 커밋 `1a68f63`(Apache-2.0) 확인. `DirectStorage` 저장소는 544 MB NuGet 바이너리를 포함하므로 CPM 클론 대신 셰이더만 Apache-2.0 고지 유지 하에 Slang으로 포팅하고, `NVIDIA/libdeflate`(999 KB)를 CPM으로 링크. | 64 KiB `TileStream` 단일 포맷을 CPU 참조·벤더 중립 컴퓨트·`VK_NV_memory_decompression` 3경로가 그대로 공유. |
| 서명·해시 라이브러리 | `LoupVaillant/Monocypher` 태그 `4.0.3`(커밋 `ab2b16d`, BSD-2-Clause / CC0-1.0, 외부 의존성 0). | Ed25519 + BLAKE2b-256 정적 링크(`yr_monocypher`), Windows CSPRNG `BCryptGenRandom`으로 런타임 키 생성. |

허용 라이선스 감사: `python -B scripts/check_third_party_licenses.py` 및 `--self-test` 모두 **OK** (`THIRD_PARTY_LICENSES.md` 고지 반영 완료).

## 3. 이중 경로 GPU GDeflate 성능 및 비트 일치 검증

RTX 3070 Laptop 8 GB(Release 빌드, 7회 반복 중앙값, Vulkan 검증 레이어 활성 상태, 검증 오류 **0건**):

| 멀티 씬 워크로드 | 원본(MiB) | `.pak`(MiB, 비율) | GDeflate 타일 | CPU 참조 (ms) | 컴퓨트 GPU 커널 (ms, GB/s) | `VK_NV` GPU 커널 (ms, GB/s) | GPU 배속(vs CPU) | 비트 일치(HW==Comp==CPU) |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | :---: |
| Outpost (소형: BC7 1K×2 + 소형 16 + 메시 1 + 지형 512²) | 5.09 | 2.69 (52.8%) | 93 | 86.17 | 11.72 (0.43 GB/s) | **4.23** (**1.19 GB/s**) | **20.4×** (NV) / 7.4× (Comp) | **100% 일치** |
| Coast (중형: BC7 2K×2·1K×1 + 소형 24 + 메시 2 + 지형 1024²) | 21.61 | 10.60 (49.1%) | 363 | 323.01 | 12.66 (1.70 GB/s) | **12.38** (**1.74 GB/s**) | **26.1×** (NV) / 25.5× (Comp) | **100% 일치** |
| Canyon (대형: BC7 2K×4 + 소형 32 + 메시 3 + 지형 1536²) | 44.45 | 22.59 (50.8%) | 734 | 722.18 | **18.78** (**2.36 GB/s**) | 22.52 (1.97 GB/s) | 32.1× (NV) / **38.5×** (Comp) | **100% 일치** |

- Zstd 1.6.0 CPU 일반 에셋(씬 JSON·스크립트 14~28개) 해제 중앙값: Outpost **2.21 ms**, Coast **3.33 ms**, Canyon **4.26 ms** (압축률 ~5% 수준).
- 호스트 업로드 + GPU 해제 + CPU 리드백까지 포함한 종단간 총시간: Outpost NV 20.7 ms / Comp 35.3 ms, Coast NV 78.3 ms / Comp 64.4 ms, Canyon NV 134.9 ms / Comp 138.2 ms (CPU 단일 스레드 722.2 ms 대비 5.2~5.4배 빠름). OS 페이지 캐시 상 비압축 루스 읽기 시간은 8.8 / 18.2 / 29.6 ms.
- 저장소 실제 씬 4종(`pathd_d12`, `ms1_coast`, `ms1_canyon`, `ms1_meadow`) DAG 쿠킹: 씬 JSON 및 로컬 스크립트 압축률 9~10%, Zstd 1.6.0 복원 0.4~1.4 ms (미다운로드 CC0 외부 참조 34~70건은 누락 목록에 보고).
- 그림: [`shots/g4a_decompress_throughput.jpg`](shots/g4a_decompress_throughput.jpg), [`shots/g4a_multiscene_load_compare.jpg`](shots/g4a_multiscene_load_compare.jpg).

## 4. 보안 무결성·마운트 우선순위·픽셀 동일성 검증

- **변조 차단 5종 + CMake 버전 거부**:
  1. 서명(`header[64..128)`) 1비트 변조 → 마운트 즉시 차단
  2. 매니페스트 JSON 1비트 변조 → 마운트 즉시 차단
  3. 압축 페이로드 1비트 변조 → `verify_full` 및 읽기 시 BLAKE2b-256 불일치로 차단
  4. 파일 끝 트레일링 바이트 추가 → 마운트 즉시 차단
  5. 미신뢰 공개키 → 마운트 즉시 차단
  6. Zstd `1.5.7` 헤더 → `cmake/CheckZstdVersion.cmake`가 `FATAL_ERROR`로 거부 (`1.6.0` 통과)
- **마운트 우선순위**: `Patch`, `Base`, `Dlc` 역순 마운트에서도 `Patch > Dlc > Base` 및 언마운트 시 하위 계층 폴백 확인 (`yr_vfs_tests`).
- **렌더 픽셀 동일성(기능 OFF 기본값 및 루스 vs `.pak`)**:
  - **기능 OFF 기본값(0 픽셀 차이 근거)**: 직전 기준 커밋 `15e6c6c` 대비 `042021a` diff에서 `engine/render/` 및 기존 모든 렌더 셰이더(`shaders/pbr|passes|postfx|atmosphere|clouds|rdg|rt|skin|ui|vfx`) 변경 **0줄**. `engine/rhi`는 `VK_NV_memory_decompression` 확장 조회와 미호출 시 실행되지 않는 `decompress_memory_gdeflate()`만 추가했고, `engine/runtime`도 `mount_pak()`을 부르지 않으면 `pak_vfs`/`gpu_gdeflate`를 초기화·호출하지 않는다(단, 별도 `15e6c6c` 기준 바이너리를 새로 빌드한 2-way 1080p 이미지 diff는 생략하고 코드 경로 불변 + 아래 루스 vs `.pak` 실측으로 확인).
  - **루스 vs `.pak` 실측**: `lighting_lab.yun.scene.json`을 루스 파일과 서명 `.pak` 경로로 각각 `yunreal_cli render`(640×360) 후 비교 → **SSIM = 1.000000, 최대 절대 픽셀 차이 = 0, Vulkan 검증 오류 = 0**.
- 그림: [`shots/g4a_scene_loose_vs_pak_diff.jpg`](shots/g4a_scene_loose_vs_pak_diff.jpg), [`shots/g4a_security_and_priority_matrix.jpg`](shots/g4a_security_and_priority_matrix.jpg).

## 5. 회귀 확인 및 `perf_gate`

- `yr_vfs_tests` (Debug & Release): **5개 테스트 케이스 159개 단언 전부 PASS**, Vulkan 검증 오류 **0**.
- `/W4 /WX` Debug & Release 전체 빌드: 엔진·앱·테스트 타깃 경고 **0건**(`engine_warnings = 0`; Release 전체 로그의 `warning Cxxxx` 111건은 전부 `cpm-cache`/`_deps` 서드파티 코드).
- `perf_gate` (`scripts/perf_budgets/pathd_ms1.json`, 1080p, `--runs 3`, [`results/perf_gate.txt`](results/perf_gate.txt)): **정식 경로 D 에셋 구성(73/73 참조 누락 0, `fetch_assets.ps1` 3목록 MD5 검증 + `scene_b/tools/gen_assets.py` + `prepare_path_d.ps1` + D5~D12 체인)** 으로 최신 `origin/main`(`042021a`)에서 재측정 — **5개 장면 전부 PASS (종료 코드 0)**

| 장면 | p50 (ms) | p95 (ms) | p99 (ms) | p99/p50 | hitch (%) | heap p50 / p99 | steady 파이프라인 | 검증 오류 | 판정 |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | :---: |
| `pathd_d12_player` | **13.21** | 14.62 | 14.92 | 1.13 | 0.00 | 5,289 / 5,576 | 0 | 0 | **PASS** |
| `pathd_d12_review_cam` | **13.29** | 13.69 | 14.46 | 1.09 | 0.00 | 5,289 / 5,576 | 0 | 0 | **PASS** |
| `ms1_coast_player` | **4.48** | 5.22 | 5.97 | 1.26 | 0.00 | 1,755 / 1,999 | 0 | 0 | **PASS** |
| `ms1_canyon_player` | **1.96** | 2.60 | 3.20 | 1.63 | 0.00 | 1,665 / 1,783 | 0 | 0 | **PASS** |
| `ms1_meadow_player` | **2.56** | 3.02 | 3.84 | 1.51 | 0.00 | 1,648 / 1,794 | 0 | 0 | **PASS** |

- **정정 이력**: 초판 기록(`514454b`/`042021a`)의 `pathd_d12` p50 `7.70 / 7.76 ms`(heap p99 `2,962`)는 클린 워크트리에 경로 D 생성·CC0 에셋 70건이 빠져 폴백 구체로 렌더된 비정상 값이었습니다. 정식 경로 D 에셋(누락 0, 증거 캡처 `%LOCALAPPDATA%\YunReal\phase_g4_shots\g4a_pathd_d12_official_1080p.png`)으로 재측정한 `13.21 / 13.29 ms`(heap p50 `5,289` / p99 `5,576`)는 직전 G3(`1c722a0`) 기준선(`13.21 / 13.20 ms`, heap `5,288 / 5,572`)과 일치합니다. MS1 3장면(`coast`/`canyon`/`meadow`)은 G2-b·G3-b 기준과 동일하게 `stage3` 외부 에셋 미다운로드 상태로 측정했습니다(`4.48 / 1.96 / 2.56 ms` vs G3 `4.38 / 1.94 / 2.55 ms`).

- 리베이스 뒤 Debug 전체 테스트 스위트(`ctest`, `origin/main` `15e6c6c` 위 리베이스 트리): **1,116개 중 1,113개 통과, 실패 0, 건너뜀 3**(선택 Steam Audio 런타임 미활성 3건). `sdk/ts` `npm ci` 후 TS/esbuild 53개 포함 전 항목 통과 확인 후 `sdk/ts/node_modules` 및 워크스페이스 `build/` 삭제.

## 6. 산출물 및 사용 방법

- 전체 해상도 캡처(소유자 승인 전까지 보관): `%LOCALAPPDATA%\YunReal\phase_g4_shots\g4a_*.png`
- 포트폴리오용 경량 JPG 4종: [`shots/`](shots/)
- CLI 사용 예시:
  ```powershell
  # 1) 일회성 Ed25519 키쌍 생성 (개인키는 절대 커밋 금지)
  yunreal_cli pak keygen --pub build/pub.key --sec build/sec.key
  # 2) 씬 의존성 그래프를 서명된 .pak으로 쿠킹
  yunreal_cli pak cook --name base --root <asset_root> --scene <scene.yun.scene.json> --layer base --key build/sec.key --out build/base.pak
  # 3) 서명 및 전 엔트리 BLAKE2b-256 무결성 검증 (변조 시 종료코드 2)
  yunreal_cli pak verify --pak build/base.pak --pub build/pub.key
  # 4) CPU Zstd/GDeflate vs 벤더 중립 컴퓨트 vs VK_NV_memory_decompression 벤치마크 & 비트 일치 검증
  yunreal_cli pak bench --pak build/base.pak --pub build/pub.key --runs 5
  ```
