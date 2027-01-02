# 오프라인 C++ 배치·스트리밍 유틸리티 압축 규칙

원본 참고: NVlabs/nanolize `nano-code2video/skill/references/cpp.md`(Apache-2.0)에서 YunReal 표준과 충돌하지 않는 규칙만 선별 압축했다.

- **YunReal 표준 우선(충돌 제외)**: 엔진·도구 C++ 코드는 `docs/architecture/01-cpp23-standards.md`와 `AGENTS.md`를 따른다(**C++23**, **MSVC `/W4 /WX /utf-8`**, `scripts/build.ps1` CMake/Ninja, `yr::Result<T>`). 원본의 `g++ -std=c++17`·`bash render.sh`·`rm -r build` 규칙은 적용하지 않는다.
- **프레임·오디오 길이 정확 일치**: 오프라인 캡처·영상 결합 도구는 `N_FRAMES = round(DUR * FPS)`와 `N_SAMPLES = round(DUR * SR)`을 정확히 맞춘다. muxer 강제 자르기 플래그(`-shortest` 등)로 길이 오차를 숨기지 않는다.
- **고정 간격 진행 로그**: 배치 렌더·처리 루프는 매 프레임 로그를 찍지 않고 고정 간격(예: 180프레임마다)으로 `stderr`에 1줄만 출력해 출력량과 파이프 병목을 줄인다.
- **상수 리터럴 고정**: 해상도(`1280x720` 등)·FPS·샘플레이트는 설정이 없을 때 명확한 상수로 고정해 재현성을 유지한다.
