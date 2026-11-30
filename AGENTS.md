# YunReal Engine — 에이전트 규칙 및 프로젝트 가이드라인

이 문서는 `YunReal` 프로젝트에서 동작하는 모든 AI 에이전트(`Antigravity`, `Codex`, `Claude`, 서브에이전트 및 Orca Orchestration 워커)에게 적용됩니다.

## 1. 언어 정책 (필수 준수)

- **모든 출력 및 문서 = 한국어 (무조건 한글)**:
  - 모든 마크다운 파일(`.md`), 기술 문서, 아키텍처 문서, ADR, 아티팩트, 보고서, 작업 계획서, 태스크 명세서, git 커밋 메시지, 답변, 설명, 진행 상황 보고, 질문, 요약을 **한국어**로 작성합니다.
  - 정확한 파일 경로, 코드 식별자, CLI 명령어, 표준 기술 용어는 원형을 보존하되, 설명 문장은 자연스러운 한국어로 서술합니다.
- **소스 코드 및 식별자 = 영어**:
  - 모든 C++ 소스 코드, 타입명, 함수명, 변수명 및 스키마 식별자는 **영어**로 작성합니다.

## 2. 아키텍처 및 빌드 참조 문서

- 아키텍처 개요 및 레이어 구조: `docs/architecture/00-overview.md`
- 라이브러리 스택 ADR: `docs/adr/0001-library-stack.md`
- C++23 표준 및 코딩 규칙: `docs/architecture/01-cpp23-standards.md`
- RHI 및 렌더 그래프: `docs/architecture/02-rhi-and-render-graph.md`
- ECS 및 씬 스키마: `docs/architecture/03-ecs-and-scene-schema.md`
- 스크립팅 및 핫 리로드: `docs/architecture/04-scripting-and-hotreload.md`
- AI 브릿지 및 MCP: `docs/architecture/05-ai-bridge-and-mcp.md`
- 오케스트레이션 DAG: `docs/architecture/06-orchestration-dag.md`

### 표준 빌드 및 테스트 명령어

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Preset windows-msvc-debug -Test
```

- 공용 CPM 소스 캐시 기본 경로: `%LOCALAPPDATA%\YunReal\cpm-cache`.
- HKLM Windows 레지스트리 키는 수정하지 마십시오. Vulkan Loader 레지스트리 조회가 필요할 경우 `scripts/build.ps1`이 프로세스 범위의 `VK_ICD_FILENAMES` 대체 경로를 제공합니다.

## 3. 핵심 엔지니어링 제약 사항

- **단방향 의존성 규칙 (Layer 4 -> Layer 0)**: 하위 레이어는 상위 레이어의 헤더를 포함하거나 링크 타깃으로 참조해서는 안 됩니다 (`yr_core`: Layer 0; `yr_platform`, `yr_rhi`, `yr_ecs`: Layer 1; `yr_asset`, `yr_render`, `yr_physics`, `yr_animation`, `yr_audio`: Layer 2; `yr_scene`, `yr_script`: Layer 3; `yr_ai_bridge`, `yr_runtime`, `apps/*`: Layer 4).
- **C++23 코딩 표준 준수**:
  - MSVC `/W4 /WX` 및 `/utf-8` 옵션에서 경고 없이(Zero Warnings) 깔끔하게 컴파일되어야 합니다.
  - 실패 가능한 `yr_*` 엔진 API는 YunReal 경계를 넘어 예외를 던지지 않고 `yr::Result<T>` (`std::expected<T, yr::Error>`)를 반환합니다.
  - `Flecs` / `Glaze`로 리플렉션되는 컴포넌트와 보고서 구조체는 C++23 애그리게이트 구조체(공개 멤버, 기본 멤버 초기화자 사용, 사용자 정의 생성자 없음)로 유지하여 JSON 직렬화 및 `glz::write_json_schema<T>()`가 자동 유지되도록 합니다.
  - GPU 및 애셋 핸들에는 원시 소유 포인터 대신 세대 기반(Generational) `yr::Handle<Tag>`를 사용합니다. 각 파일은 간결하고 모듈화된 상태를 유지합니다(목표: 400줄 미만).
- **Orca 오케스트레이션 작업 소유권**:
  - 하위 워크트리의 워커는 작업 명세(Task Spec)에 명시적으로 할당된 파일 및 디렉터리만 수정해야 합니다.
  - 공개 계약 헤더(`engine/*/include/yunreal/...`)와 루트 CMake 파일은 명시적으로 잠금 해제되지 않는 한 코디네이터(Coordinator) 전용 소유로 유지됩니다.
