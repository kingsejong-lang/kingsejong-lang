# 연구 노트

구현에 들어가기 전에 작성한 핵심 아키텍처 조사 문서다. 현재 코드의 동작을 설명하는 일반 사용자 문서는 아니며, 문서 사이트에는 싣지 않는다(`site/.vitepress/config.mts` 의 `srcExclude: ['research/**']`).

| 문서 | 내용 | 현재 상태 |
|---|---|---|
| [KOREAN_WORKFLOW_IR_ANALYSIS.md](KOREAN_WORKFLOW_IR_ANALYSIS.md) | 한국어 절차문/워크플로우 IR 아키텍처, Zero-Guessing 원칙, Phase 1~4 계층 설계 | Phase 1·2 완료, Phase 3·4 일부 완료; 남은 것은 [작업 플랜](../WORK_PLAN.md) 트랙 B의 표에 있음 |
| [KOREAN_SENTENCE_PROGRAMMING.md](KOREAN_SENTENCE_PROGRAMMING.md) | 한국어 문장 프로그래밍 초기 설계 초안 (2026-11-30) | 아카이브 보존; Phase 1~4 로 일부 구현; 남은 것은 [작업 플랜](../WORK_PLAN.md) 트랙 B의 표에 있음 |

완료된 Phase 1·2 설계/검증 명세, 스파이크 보고서, 그리고 폐기/보류된 JIT·LLVM 조사 노트는 git 커밋 이력에 보존되어 있다.
