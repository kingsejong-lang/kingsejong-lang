# KingSejong 온라인 플레이그라운드

KingSejong 언어(`.ksj`)와 한국어 절차문 워크플로우(`.md`)를 웹 브라우저에서 바로 편집·컴파일·실행할 수 있는 온라인 플레이그라운드입니다.

## 🚀 빠른 시작

### 1. 의존성 설치

Node.js 26 LTS 를 권장합니다(최소 22.12). 저장소 루트의 `.nvmrc` 가 CI 와 같은 버전을 가리킵니다.

```bash
cd web
npm install
```

### 2. WASM 모듈 및 스키마 준비

플레이그라운드를 실행하기 전에 WebAssembly 모듈을 빌드하고 도메인 스키마를 준비합니다:

```bash
# 프로젝트 루트에서
./scripts/build-wasm.sh
cp stdlib/korean_ir/schema.json web/public/schema.json
```

빌드된 WASM 파일(`kingsejong.js`, `kingsejong.wasm`)은 자동으로 `web/public/` 디렉토리로 복사됩니다. `schema.json`이 없으면 플레이그라운드는 WASM 내장 최소 스키마로 자동 폴백합니다.

### 3. 개발 서버 실행

```bash
npm run dev
```

브라우저에서 `http://localhost:3000` 으로 자동 접속됩니다.

## 📦 빌드

프로덕션 빌드:

```bash
npm run build
```

빌드된 파일은 `dist/` 디렉토리에 생성됩니다.

빌드 결과 미리보기:

```bash
npm run preview
```

## 🛠 기술 스택

- **Vite**: 빠른 개발 서버 및 빌드 도구
- **Monaco Editor**: VS Code와 동일한 에디터 (`kingsejong` & `kingsejong-workflow` 커스텀 구문 강조 포함)
- **WebAssembly**: 브라우저에서 AST 평가기와 스택 바이트코드 VM을 네이티브 속도로 실행
- **Vanilla JavaScript**: 프레임워크 없이 가볍고 안전한 DOM 구성

## 📁 프로젝트 구조

```
web/
├── public/                    # 정적 파일
│   ├── kingsejong.js          # WASM 래퍼 (빌드 후 생성)
│   ├── kingsejong.wasm        # WASM 바이너리 (빌드 후 생성)
│   └── schema.json            # 한국어 IR 도메인 스키마 (선택/권장)
├── src/
│   ├── main.js                # 메인 애플리케이션 로직 (이중 모드·이중 엔진)
│   ├── kingsejong-language.js # Monaco 커스텀 언어 정의 (.ksj / .md)
│   ├── examples.js            # 예제 프로그램 모음 (.ksj + 워크플로우 .md)
│   └── styles/
│       └── main.css           # 스타일시트
├── index.html                 # HTML 템플릿
├── vite.config.js             # Vite 설정
├── package.json
└── README.md
```

## ✨ 주요 기능 (v0.9.0)

### 1. 이중 모드 & 이중 엔진

- **모드 전환**:
  - `KingSejong (.ksj)`: 일반 KingSejong 프로그램 편집·실행
  - `한국어 워크플로우 (.md)`: `## 절차` 게이트 기반 한국어 마크다운 절차문 편집·컴파일·실행
- **엔진 전환**:
  - `평가기 (AST)`: 기본 AST 인터프리터 실행
  - `바이트코드 VM`: 스택 바이트코드 컴파일러 + VM 실행
- **실행 격리**: 실행 및 예제 전환 시 인터프리터 상태를 초기화해 이전 실행의 변수·함수 누수를 방지합니다.

### 2. 한국어 워크플로우 (.md) 도구

- **🔍 변환 미리보기**: 워크플로우 문서를 KingSejong 코드로 컴파일하고 `outcome`, 진단(`diagnostics`), 감지된 보안/불변 제약(`constraints`), Layer 2 중의성 해소 후보(`disambiguation`)를 표시하며, 선택한 후보를 버튼 한 번으로 에디터에 적용할 수 있습니다.
- **🔧 오타 교정**: `fmt --fix` 기반의 안전한 오타 자동 교정을 적용하고, 권한 동사·정의 위치 등 차단된 항목은 경고로 안내합니다.

### 3. Monaco 한국어 구문 강조 & 단축키

- `kingsejong` / `kingsejong-workflow` 커스텀 Monarch 토크나이저 및 주석(`#`, `/* */`) 설정
- 단축키:
  - `Ctrl + Enter`: 코드 실행
  - `Ctrl + /`: 주석 토글

### 4. 예제 갤러리

- 기본/모던 `.ksj` 예제 13종(기초, 제어문, 함수·클로저, 배열 파이프라인, `각각에 대해`·진법 리터럴, 패턴 매칭·예외 처리, 클래스)과 한국어 절차문 워크플로우(`.md`) 예제 5종을 필터 탭과 함께 제공합니다.

## 🐛 문제 해결

### WASM 모듈을 로드할 수 없습니다

**원인**: WASM 파일이 `public/` 디렉토리에 없습니다.

**해결**:
```bash
cd ..
./scripts/build-wasm.sh
cp stdlib/korean_ir/schema.json web/public/schema.json
```

### Monaco Editor가 표시되지 않습니다

**원인**: 의존성이 설치되지 않았거나 Vite가 제대로 실행되지 않았습니다.

**해결**:
```bash
rm -rf node_modules
npm ci
npm run dev
```

## 📄 라이선스

MIT License

---

**버전**: v0.9.0
**작성자**: KingSejong Team
