# Phase G1-b(항목 235) — 솔직한 한계 및 미달 기록

정량 검증 근거는 [`LOG.md`](LOG.md)와 [`results/`](results/)에 있다. 항목 235의 핵심 목표(7개 화면 Push/Pop 스택, G1-a 입력 컨텍스트 스택 + 오디오 스냅샷 원자 복원, RmlUi 6.3 MIT + MSDF + 오버플로우 자동 QA, `IUIBackend` 분리, 키보드/패드 단독 완주, 0픽셀·Vulkan 0오류·`perf_gate` 5/5 PASS·디버그 1027/1027 PASS)는 모두 달성했다. 아래는 현재 구현에서 확인된 솔직한 한계와 향후 확장 지점이다.

## 1. 그래픽 프리셋(`Low`/`Medium`/`High`/`Ultra`)의 런타임 파이프라인 세부 매핑 범위

- 현황: `Settings` 화면의 그래픽 프리셋 선택은 `FlowSettings::graphics_preset`과 `UserStore`(`video.graphics_preset`)에 저장·복원되며, `on_settings_applied` 콜백으로 호스트에 전달된다. 다만 현재 `yunreal_player --frontend-ui`에서는 해상도·화면 모드(`Windowed`/`Borderless`/`Fullscreen`)·오디오 음량·자막·언어를 즉시 적용하지만, 프리셋별 그림자 캐스케이드 해상도/GTAO 샘플 수/RT-GI 토글의 세밀한 렌더 파이프라인 재구성은 런타임 설정 적용 훅으로 열어 둔 상태다.
- 원인: 기존 `EngineRuntime`의 렌더 품질 스위치가 `RuntimeConfig`(초기화 시점)와 씬 `PostProcessVolume`에 분산되어 있어, 이번 단계에서 기존 렌더 파이프라인 기본 경로(0픽셀·`perf_gate`)를 건드리지 않기 위해 콜백 경계로 분리했다.

## 2. MSDF 폰트 엔진의 시스템 글꼴 탐색 및 RTL/복잡 문자 성형(Shaping) 미지원

- 현황: FreeType(FTL/GPLv2)을 배제하기 위해 `RMLUI_FONT_ENGINE=none` + `yr::asset::build_msdf_atlas` + `stb_truetype`(MIT)로 구현했다. 라틴·독일어 움라우트·한글·일본어 가나/한자 렌더링과 커닝은 정상 동작하지만, 아랍어/히브리어 RTL 양방향 배치나 합자(OpenType GSUB/GPOS, HarfBuzz 수준)는 지원하지 않는다.
- 또한 저장소에 별도 라이선스 폰트 파일을 복제하지 않았으므로, 런타임은 Windows 시스템 폰트(`malgun.ttf`, `YuGothM.ttc` 등)를 탐색하고 글꼴이 없는 최소 환경에서는 합성 메트릭 폴백으로 레이아웃/오버플로우 검증을 유지한다.
- 미세 시각 메모: `malgun.ttf` 일부 글리프(`7`, `o` 등)는 MSDF 셀 경계 0.5-texel 인셋 적용 후에도 폰트 자체의 음수 좌측 베어링/오버행이 작은 글꼴 크기에서 1px 수준으로 나타날 수 있어, 추후 글리프별 개별 바운딩 박스 오프셋 패킹(`MsdfAtlas` 비균일 셀)으로 확장하면 더욱 깔끔해진다.

## 3. RmlUi 고급 렌더 레이어(`PushLayer`/`CompileFilter` 블러·마스크) 미구현

- 현황: `RmlUiRhiRenderer`는 RmlUi 6.3의 필수 렌더 인터페이스(정점/인덱스 컴파일, 변환 행렬 `SetTransform`, 시저 클리핑 `SetScissorRegion`, 일반 RGBA 텍스처, MSDF 아틀라스, Premultiplied Alpha 블렌딩)를 모두 순수 `yr::rhi`로 구현했다. 반면 선택적 고급 필터(`backdrop-filter: blur()`, `clip-mask` 스텐실 합성)는 기본 no-op을 유지한다.
- 근거: 7개 프론트엔드 화면과 비주얼 디버거에 불필요한 오프스크린 렌더 타깃 할당을 피하고, VRAM/프레임 비용을 최소화하기 위한 의도적 절제다.

## 4. `perf_gate` 3회차 공유 GPU 변동 기록

- 현황(`results/perf_gate.txt`): 1·2회차는 전 장면이 매우 안정적(예: `pathd_d12_player` p50 `8.10~8.54 ms`, p99 `12.74~12.85 ms`, `bg 0~1%`)이었으나, 3회차 후반에 OS/백그라운드 GPU 스파이크(`bg 8%`)가 순간 유입되어 3회차 단독 수치가 상승했다. `perf_gate.py`의 3회 중앙값 판정은 전 5개 장면 모두 **PASS**(`p50 1.98~8.82 ms`, `p99/p50 1.33~1.57`, `hitch 0.00%`)했다.
