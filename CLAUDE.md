# YunReal Engine — Claude 에이전트 가이드

기본 프로젝트 규칙 문서인 [AGENTS.md](AGENTS.md)를 반드시 읽고 준수하십시오.

## 필수 언어 정책

- **모든 출력 및 문서 = 한국어 (무조건 한글)**: 모든 마크다운 파일(`.md`), 기술 문서, 아키텍처 문서, ADR, 아티팩트, 보고서, 작업 계획서, 커밋 메시지, 사용자 메시지 및 요약을 **한국어**로 작성합니다.
- **소스 코드 및 식별자 = 영어**: 코드, 식별자, 스키마는 **영어**로 작성합니다. 정확한 파일 경로, 코드 식별자, CLI 명령어는 원형을 유지합니다.

## 엔지니어링 체크리스트

- 엄격한 Layer 4 -> Layer 0 단방향 의존성 규칙을 준수하십시오 (`docs/architecture/00-overview.md`).
- 경고 없는 C++23 컴파일(`/W4 /WX`, `/utf-8`), `yr::Result<T>` (`std::expected`) 에러 처리, 세대 기반 `yr::Handle<Tag>`, Glaze/Flecs 컴포넌트를 위한 C++23 애그리게이트 구조체 규칙을 적용하십시오.
- 변경 사항은 다음 명령어로 검증하십시오: `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-debug -Test`.
