# KingSejong 설정 파일 가이드

> **대상**: Linter 및 Formatter 설정 방법

---

## 개요

KingSejong 언어는 코드 품질 향상을 위한 **Linter**와 **Formatter**를 제공합니다.
프로젝트 루트에 설정 파일을 배치하여 팀 전체의 코딩 스타일을 통일할 수 있습니다.

---

## 1. Linter 설정 (`.ksjlint.json`)

### 1.1 기본 설정

프로젝트 루트에 `.ksjlint.json` 파일을 생성하세요:

```json
{
  "rules": {
    "unused-variable": "warning",
    "dead-code": "warning",
    "no-self-comparison": "warning",
    "constant-condition": "warning",
    "empty-block": "warning",
    "no-magic-number": "hint",
    "no-shadowing": "warning",
    "no-unused-parameter": "warning",
    "naming-convention": "warning",
    "function-complexity": "warning",
    "unused-import": "warning",
    "import-order": "warning",
    "josa-agreement": "warning"
  }
}
```

### 1.2 규칙 심각도 레벨

각 규칙에 다음 심각도를 설정할 수 있습니다:

| 심각도 | 설명 | 동작 |
|--------|------|------|
| `"off"` | 비활성화 | 규칙 적용 안 함 |
| `"hint"` | 힌트 | 개선 제안만 표시 |
| `"info"` | 정보 | 정보성 메시지 표시 |
| `"warning"` | 경고 | 경고 메시지 표시 |
| `"error"` | 에러 | 에러로 처리 (빌드 실패 가능) |

적은 심각도는 그 규칙의 모든 알림에 적용됩니다. 기본 심각도가 둘로 나뉘는 규칙은 [규칙 문서의 설정 방법](LINTER_RULES.md#설정-방법) 을 보세요.

### 1.3 사용 가능한 규칙

규칙마다의 뜻과 예는 [규칙 문서](LINTER_RULES.md#규칙-설명) 에 있다.

### 1.4 고급 설정

규칙별로 세부 옵션을 설정할 수 있습니다:

```json
{
  "rules": {
    "unused-variable": {
      "severity": "warning",
      "enabled": true
    },
    "no-magic-number": {
      "severity": "hint",
      "enabled": true
    }
  }
}
```

### 1.5 사용 예제

```bash
# Linter 실행
kingsejong lint myfile.ksj

# 설정 파일 지정
kingsejong lint --config .ksjlint.json myfile.ksj
```

---

## 2. Formatter 설정 (`.ksjfmt.json`)

### 2.1 기본 설정

프로젝트 루트에 `.ksjfmt.json` 파일을 생성하세요:

```json
{
  "indentSize": 4,
  "useSpaces": true,
  "spaceAroundOperators": true,
  "spaceAfterComma": true,
  "spaceBeforeBrace": true,
  "maxLineLength": 100
}
```

### 2.2 설정 옵션

#### 2.2.1 `indentSize` (들여쓰기 크기)

- **타입**: 정수
- **기본값**: `4`
- **설명**: 들여쓰기 공백 또는 탭의 개수

```ksj
# indentSize: 4
함수 예제() {
    만약 (참) {
        출력("4칸 들여쓰기")
    }
}

# indentSize: 2
함수 예제() {
  만약 (참) {
    출력("2칸 들여쓰기")
  }
}
```

**권장 설정**: `4`

#### 2.2.2 `useSpaces` (공백 사용)

- **타입**: 불린
- **기본값**: `true`
- **설명**: 들여쓰기에 공백을 사용할지, 탭을 사용할지 결정

```json
{
  "useSpaces": true   // 공백 사용 (권장)
}
```

```json
{
  "useSpaces": false  // 탭 사용
}
```

**권장 설정**: `true`

#### 2.2.3 `spaceAroundOperators` (연산자 주변 공백)

- **타입**: 불린
- **기본값**: `true`
- **설명**: 연산자 앞뒤에 공백 추가

```ksj
정수 a = 1
정수 b = 2

# spaceAroundOperators: true
정수 결과 = a + b

# spaceAroundOperators: false
정수 결과=a+b
```

**권장 설정**: `true`

#### 2.2.4 `spaceAfterComma` (쉼표 뒤 공백)

- **타입**: 불린
- **기본값**: `true`
- **설명**: 쉼표 뒤에 공백 추가

```ksj
# spaceAfterComma: true
함수 예제(a, b, c) {
    배열 숫자들 = [1, 2, 3]
}

# spaceAfterComma: false
함수 예제(a,b,c) {
    배열 숫자들 = [1,2,3]
}
```

**권장 설정**: `true`

#### 2.2.5 `spaceBeforeBrace` (중괄호 앞 공백)

- **타입**: 불린
- **기본값**: `true`
- **설명**: 여는 중괄호 `{` 앞에 공백 추가

```ksj
# spaceBeforeBrace: true
함수 예제() {
    만약 (참) {
        출력("공백 있음")
    }
}

# spaceBeforeBrace: false
함수 예제(){
    만약 (참){
        출력("공백 없음")
    }
}
```

**권장 설정**: `true`

#### 2.2.6 `maxLineLength` (최대 줄 길이)

- **타입**: 정수
- **기본값**: `100`
- **설명**: 한 줄의 최대 문자 수 (자동 줄 바꿈은 아직 미지원)

```ksj
# maxLineLength: 80
함수 매우긴함수이름(
    매개변수1,
    매개변수2,
    매개변수3
) {
    # 80자 초과 시 경고
}
```

**권장 설정**: `100` (프로젝트에 따라 80~120)

### 2.3 프로파일별 설정

팀별 코딩 스타일에 맞는 프로파일을 선택할 수 있습니다:

#### Google 스타일

```json
{
  "indentSize": 2,
  "useSpaces": true,
  "spaceAroundOperators": true,
  "spaceAfterComma": true,
  "spaceBeforeBrace": true,
  "maxLineLength": 80
}
```

#### Microsoft 스타일

```json
{
  "indentSize": 4,
  "useSpaces": true,
  "spaceAroundOperators": true,
  "spaceAfterComma": true,
  "spaceBeforeBrace": true,
  "maxLineLength": 120
}
```

#### 컴팩트 스타일

```json
{
  "indentSize": 2,
  "useSpaces": true,
  "spaceAroundOperators": false,
  "spaceAfterComma": true,
  "spaceBeforeBrace": false,
  "maxLineLength": 100
}
```

### 2.4 사용 예제

```bash
# 파일을 제자리에서 포맷한다 (표준 출력으로 내보내는 옵션은 없다)
kingsejong fmt myfile.ksj

# 설정 파일 지정
kingsejong fmt --config .ksjfmt.json myfile.ksj
kingsejong fmt --check a.ksj b.ksj   # 고치지 않고 포맷이 필요한 파일만 알린다 (있으면 종료 코드 1)
```

포매터는 쓰기 전에 결과를 다시 파싱해 원본과 구문 트리·주석이 같은지 확인한다. 다르면 파일을 그대로 두고 종료 코드 1 로 끝난다.

---

## 3. VS Code 통합

### 3.1 설정 파일 자동 인식

KingSejong VS Code 확장은 문서 포맷(Shift+Alt+F, 저장 시 포맷)에 작업 공간 폴더의 `.ksjfmt.json` 을 씁니다. 이 파일의 값은 편집기 설정(`kingsejong.formatter.*`)보다 우선합니다. 린터 설정(`.ksjlint.json`)은 언어 서버가 문서 폴더부터 위로 올라가며 찾아 편집기의 린터 경고에 쓰고, 파일을 고치면 열린 문서의 경고가 바로 바뀝니다. `kingsejong.lint.enable` 을 끄면 편집기에서 린터 경고를 내지 않습니다.

### 3.2 VS Code 설정 예제

`.vscode/settings.json`:

```json
{
  "kingsejong.formatter.enable": true,
  "kingsejong.formatter.indentSize": 4,
  "editor.formatOnSave": true
}
```

---

## 4. CI/CD 통합

### 4.1 GitHub Actions

```yaml
name: KingSejong CI

on: [push, pull_request]

jobs:
  lint:
    runs-on: ubuntu-latest
    steps:
      - uses: actions/checkout@v2
      - name: Run Linter
        run: |
          kingsejong lint --config .ksjlint.json **/*.ksj
```

### 4.2 Pre-commit Hook

`.git/hooks/pre-commit`:

```bash
#!/bin/bash

# Linter 실행
kingsejong lint --config .ksjlint.json $(git diff --cached --name-only --diff-filter=ACM | grep '\.ksj$')

if [ $? -ne 0 ]; then
    echo "Linter에서 에러가 발견되었습니다. 수정 후 다시 커밋하세요."
    exit 1
fi

# Formatter 실행
kingsejong fmt --config .ksjfmt.json $(git diff --cached --name-only --diff-filter=ACM | grep '\.ksj$')

git add $(git diff --cached --name-only --diff-filter=ACM | grep '\.ksj$')
```

---

## 5. 마이그레이션 가이드

### 5.1 기존 프로젝트에 적용

```bash
# 1. 프로젝트 루트에 기본 설정 파일 생성
cd your-project
cp path/to/kingsejong-lang/examples/.ksjlint.json .
cp path/to/kingsejong-lang/examples/.ksjfmt.json .

# 2. 전체 프로젝트 포맷팅
find . -name "*.ksj" -exec kingsejong fmt {} \;

# 3. Lint 검사
find . -name "*.ksj" -exec kingsejong lint {} \;
```

### 5.2 팀 설정 공유

설정 파일을 Git에 커밋하여 팀 전체가 동일한 코딩 스타일을 사용하도록 합니다:

```bash
git add .ksjlint.json .ksjfmt.json
git commit -m "feat: Linter 및 Formatter 설정 추가"
git push
```

---

## 6. 문제 해결

### 6.1 설정 파일이 인식되지 않는 경우

```bash
# 설정 파일 위치 확인
ls -la .ksjlint.json .ksjfmt.json

# 설정 파일 문법 검증
cat .ksjlint.json | jq .
cat .ksjfmt.json | jq .
```

### 6.2 특정 규칙만 비활성화

```json
{
  "rules": {
    "no-magic-number": "off",
    "no-unused-parameter": "off"
  }
}
```

### 6.3 파일별 규칙 무시

한 줄만 끄는 주석은 지원하지 않는다. 파일 하나에서만 규칙을 끄려면 그 규칙을 `"off"` 로 둔 설정 파일을 따로 만들어 `kingsejong lint --config <설정 파일> <파일>` 로 검사한다.

---

## 7. 추가 리소스

- **Linter 소스**: `src/linter/`
- **Formatter 소스**: `src/formatter/`
- **규칙 정의**: `src/linter/rules/`
- **이슈 리포트**: [GitHub Issues](https://github.com/kingsejong-lang/kingsejong-lang/issues)
