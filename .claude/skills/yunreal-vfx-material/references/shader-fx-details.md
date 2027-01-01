# 셰이더 효과(Phase I-4)·Effekseer·재질 그래프 상세

## 1. 셰이더 효과 (Phase I-4, 기본 꺼짐)

먼저 `fx.presets`에서 `use_for`를 읽고 브리프에 맞는 것만 고른다.

- **물체 표면**: `surface_fx.set {"entity":"Crate","preset":"burn_away","animate_to":1,"duration_s":1.5}`.
  - 나타나는 연출은 `dissolve.progress`를 `1`에서 시작해 `animate_to: 0`으로 보간한다.
- **화면·UI**: `screen_fx.set {"preset":"scan_reveal","reveal":{"progress":0},"animate_to":1}`.
  - 로비 배경은 `lobby_fluid`, 메뉴 등장·퇴장은 `ui_dissolve`.
- **이벤트·전환**: `screen_fx.shockwave {"entity":"Bomb","radius":4}`, 모드 전환은 `screen_fx.transition {}` 직후 장면을 바꾼다.
- **유체 배경 주의**: 유체 점도(`viscosity`)를 바꾸면 새로 굽는다(약 1~2초, 그동안 이전 룩 없이 그려짐). 매 프레임 `viscosity`를 바꾸지 말고 `speed`·색만 움직인다.
- **발광 제어**: 발광이 하얗게 뜨면 색을 밝히지 말고 `edge_intensity`·`fluid.intensity`를 낮춘다(AgX 톤매핑).

## 2. E4 교훈 (정량)

- Effekseer 1.80 CPU 경로는 인스턴스당 약 0.6 µs(10개·8.6k 인스턴스 5.1 ms)로 대량 입자에 맞지 않는다 → 스프라이트 위주는 `vfx.convert_efkefc`로 엔진 GPU 파티클(`VfxRecipe`)에 옮기고, Effekseer는 리본·궤적 강조에만 쓴다(E4 IMPOSSIBLE 1).
- 부모 노드 운동이 만드는 리본·궤적은 `VfxRecipe`로 옮길 수 없다(E4 IMPOSSIBLE 2). 변환 응답의 레이어별 `dropped` 필드를 확인한다.
- 샘플 이펙트·Material Maker 커뮤니티 재질은 라이선스 불확실로 복사 금지. 효과·재질 그래프는 자체 제작한다.
