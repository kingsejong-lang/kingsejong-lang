# KingSejong Linter 규칙 가이드

> **총 규칙 수**: 13개

---

## 목차

1. [개요](#개요)
2. [규칙 목록](#규칙-목록)
3. [규칙 설명](#규칙-설명)
4. [설정 방법](#설정-방법)
5. [커스텀 규칙 작성](#커스텀-규칙-작성)
6. [규칙 우선순위](#규칙-우선순위)
7. [규칙 비활성화](#규칙-비활성화)

---

## 개요

KingSejong Linter는 코드 품질을 향상시키기 위한 정적 분석 도구입니다. `.ksjlint.json` 파일로 규칙을 설정할 수 있습니다.

### 심각도 레벨

- **error**: 치명적 오류, 빌드 실패
- **warning**: 경고, 주의 필요
- **info**: 정보, 참고할 내용
- **hint**: 힌트, 개선 권장
- **off**: 규칙을 끔

---

## 규칙 목록

1. `unused-variable` - 사용하지 않는 변수 감지
2. `dead-code` - 도달 불가능한 코드 감지
3. `no-self-comparison` - 자기 자신과 비교 금지
4. `constant-condition` - 상수 조건문 경고
5. `empty-block` - 빈 블록 경고
6. `no-magic-number` - 매직 넘버 사용 경고
7. `no-shadowing` - 변수 섀도잉 경고
8. `no-unused-parameter` - 사용하지 않는 매개변수 경고
9. `naming-convention` - 식별자 이름 규칙
10. `function-complexity` - 함수 복잡도 상한
11. `unused-import` - 사용하지 않는 가져오기 감지
12. `import-order` - 가져오기 순서
13. `josa-agreement` - 조사가 앞 명사의 받침과 맞는지 검사

규칙은 `Linter::addDefaultRules()` 가 모두 등록하며 `kingsejong lint` 와 테스트가 이것을 쓴다.

---

## 규칙 설명

기본 심각도는 설정 파일에 그 규칙을 적지 않았을 때의 값입니다.

### 1. unused-variable

**설명**: 타입을 적어 선언했지만 사용하지 않는 변수를 감지합니다. 타입 없이 대입으로 만든 변수(`x = 10`)는 보지 않습니다. 이름이 `_` 로 시작하는 변수(`_안씀`)도 알리지 않습니다.

**기본 심각도**: `warning`

**나쁜 예**:
```ksj
정수 x = 10  # x를 사용하지 않음
출력("Hello")
```

**좋은 예**:
```ksj
정수 x = 10
출력(x)
```

---

### 2. dead-code

**설명**: 실행되지 않는 코드를 감지합니다. 같은 블록에서 `반환`, `중단`, `계속` 뒤에 문장이 있으면 알립니다.

**기본 심각도**: `warning`

**나쁜 예**:
```ksj
함수 테스트() {
    반환 10
    출력("이 코드는 실행되지 않음")  # 도달 불가능
}
```

**좋은 예**:
```ksj
함수 테스트() {
    출력("정상 실행")
    반환 10
}
```

---

### 3. no-self-comparison

**설명**: 자기 자신과의 비교를 금지합니다. `<`, `>` 는 늘 거짓이라 항상 알립니다. `==`, `!=`, `<=`, `>=` 는 값이 NaN 이면 결과가 달라지므로, 실수가 될 수 없는 이름(`정수`·`문자열`·`논리` 로 선언했거나 정수·문자열·논리 리터럴만 대입한 이름)일 때만 알립니다. 실수의 NaN 검사 `값 != 값` 은 알리지 않습니다.

**기본 심각도**: `warning`

**나쁜 예**:
```ksj
x = 10
만약 (x == x) {  # 항상 참
    출력("항상 참")
}
```

**좋은 예**:
```ksj
x = 10
y = 10
만약 (x == y) {
    출력("같음")
}
```

---

### 4. constant-condition

**설명**: 항상 참 또는 거짓인 조건문을 경고합니다. 조건이 `참`, `거짓`, 정수 리터럴 하나일 때만 알리고, `1 < 2` 같은 식은 계산해 보지 않습니다. `반복 (참)` 은 본문에 그 반복을 끝내는 `중단` 이나 `반환` 이 있으면 알리지 않습니다. 안쪽 반복문의 `중단` 은 바깥 반복을 끝내지 않지만 `반환` 은 끝냅니다.

**기본 심각도**: `warning`

**나쁜 예**:
```ksj
만약 (참) {  # 항상 참
    출력("항상 실행")
}

i가 0부터 10 미만 {
    만약 (거짓) {  # 절대 실행 안 됨
        출력("실행되지 않음")
    }
}
```

**좋은 예**:
```ksj
x = 10
만약 (x > 5) {  # 변수 기반 조건
    출력("조건부 실행")
}
```

---

### 5. empty-block

**설명**: 빈 블록을 경고합니다. 주석만 있는 블록도 빈 블록입니다.

**기본 심각도**: `warning` (본문이 빈 함수는 `info`)

**나쁜 예**:
```ksj
x = 10
만약 (x > 5) {
    # 빈 블록
}

함수 처리() {
    # 구현 없음
}
```

**좋은 예**:
```ksj
x = 10
만약 (x > 5) {
    출력("x는 5보다 큽니다")
}

함수 처리() {
    # TODO: 나중에 구현
    반환 없음
}
```

---

### 6. no-magic-number

**설명**: 매직 넘버 사용을 경고합니다. 숫자에 이름을 붙여 의미를 드러내세요. 타입을 적은 선언의 초깃값(`실수 원주율 = 3.14159`), 배열 요소, 정수 `-1`, `0`, `1`, `2` 는 알리지 않습니다. 타입 없는 대입(`원주율 = 3.14159`)의 숫자는 알립니다.

**기본 심각도**: `hint`

**나쁜 예**:
```ksj
실수 반지름 = 5.0
면적 = 반지름 * 반지름 * 3.14159
출력(면적)
```

**좋은 예**:
```ksj
실수 원주율 = 3.14159
실수 반지름 = 5.0
면적 = 반지름 * 반지름 * 원주율
출력(면적)
```

---

### 7. no-shadowing

**설명**: 외부 스코프의 변수를 가리는 것을 경고합니다. 타입을 적은 선언이 바깥의 타입 적은 선언이나 함수 매개변수를 가릴 때, 반복 변수가 바깥의 타입 적은 선언을 가릴 때 알립니다. 안쪽이든 바깥쪽이든 타입 없이 대입으로 만든 변수(`x = 2`)는 보지 않습니다.

**기본 심각도**: `warning`

**나쁜 예**:
```ksj
정수 x = 10

함수 테스트() {
    정수 x = 2  # 외부 x를 가림
    출력(x)
}

테스트()
출력(x)
```

**좋은 예**:
```ksj
정수 x = 10

함수 테스트() {
    정수 y = 2  # 다른 이름 사용
    출력(y)
}

테스트()
출력(x)
```

---

### 8. no-unused-parameter

**설명**: 사용하지 않는 함수 매개변수를 경고합니다. 다른 함수와 모양을 맞추려고 둔 매개변수처럼 일부러 쓰지 않는 매개변수는 `_` 로 시작하게 씁니다(`함수 계산(a, _b)`).

**기본 심각도**: `warning`

**나쁜 예**:
```ksj
함수 계산(a, b) {  # b를 사용하지 않음
    반환 a * 2
}
```

**좋은 예**:
```ksj
함수 계산(a, b) {
    반환 a * b
}

# 또는 필요 없으면 제거
함수 두배(a) {
    반환 a * 2
}
```

---

### 9. naming-convention

**설명**: 변수 이름의 모양을 검사합니다. `snake_case`, `camelCase`, `UPPER_SNAKE_CASE`(상수) 가운데 하나가 아니면 알립니다. 타입을 적은 선언만 보고, 한글이 든 이름은 보지 않습니다.

**기본 심각도**: `warning`

**나쁜 예**:
```ksj
정수 My_Name = 1
출력(My_Name)
```

**좋은 예**:
```ksj
정수 my_name = 1
정수 myCount = 2
정수 MAX_SIZE = 3
출력(my_name + myCount + MAX_SIZE)
```

---

### 10. function-complexity

**설명**: 분기가 많은 함수를 알립니다. 복잡도는 함수마다 1에서 시작해 조건문, 반복문, `&&`, `||` 하나마다 1씩 늘어납니다. `그리고`, `또는` 으로 쓴 조건은 세지 않습니다. 안쪽 함수의 분기는 바깥 함수에 더하지 않습니다.

**기본 심각도**: 복잡도가 10을 넘으면 `warning`, 20을 넘으면 `error`

**나쁜 예**:
```ksj
함수 당첨인가(번호) {
    만약 (번호 == 3 || 번호 == 7 || 번호 == 11 || 번호 == 15 || 번호 == 19 || 번호 == 22 ||
          번호 == 26 || 번호 == 31 || 번호 == 35 || 번호 == 40 || 번호 == 44) {
        반환 참
    }
    반환 거짓
}

출력(당첨인가(7))
```

**좋은 예**:
```ksj
배열 당첨번호 = [3, 7, 11, 15, 19, 22, 26, 31, 35, 40, 44]

함수 당첨인가(번호) {
    반환 포함(당첨번호, 번호)
}

출력(당첨인가(7))
```

---

### 11. unused-import

**설명**: 가져온 모듈의 이름을 하나도 쓰지 않는 `가져오기` 를 감지합니다. 최상위에 가져오기와 정의(대입·선언·클래스)만 있는 라이브러리 모듈은 알리지 않습니다. 모듈은 가져온 이름을 그대로 내보내므로 그 가져오기를 지우면 공개 이름이 줄어듭니다.

**기본 심각도**: `warning`

**나쁜 예**:
```ksj
가져오기 "stdlib/math"  # 사용하지 않음

출력("Hello")
```

**좋은 예**:
```ksj
가져오기 "stdlib/math"

출력(소수인가(7))
```

---

### 12. import-order

**설명**: 가져오기의 순서를 검사합니다. 표준 라이브러리(`stdlib/`)를 먼저, 직접 만든 모듈을 나중에 쓰고, 그 안에서는 알파벳 순으로 씁니다.

**기본 심각도**: `warning`

**나쁜 예**:
```ksj
가져오기 "stdlib/string"
가져오기 "stdlib/math"  # "stdlib/string" 앞에 와야 함

출력(소수인가(7))
```

**좋은 예**:
```ksj
가져오기 "stdlib/math"
가져오기 "stdlib/string"

출력(소수인가(7))
```

---

### 13. josa-agreement

**설명**: 조사가 앞 명사의 받침과 맞는지 검사합니다(`목록를` → `목록을`). 실행기는 틀린 조사도 받아들이므로 린터가 알려 줍니다. `을/를`, `이/가`, `은/는`, `로/으로` 를 보며, 영문자나 숫자로 끝나는 이름은 받침을 알 수 없어 보지 않습니다.

**기본 심각도**: `warning`

**나쁜 예**:
```ksj
목록 = [1, 2, 3]
결과 = 목록를 변환한다(함수(x) { 반환 x * 2 })
출력(결과)
```

**좋은 예**:
```ksj
목록 = [1, 2, 3]
결과 = 목록을 변환한다(함수(x) { 반환 x * 2 })
출력(결과)
```

---

## 설정 방법

### .ksjlint.json 파일

프로젝트 루트에 `.ksjlint.json` 파일을 생성합니다:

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

적지 않은 규칙은 기본 심각도로 켜집니다. 규칙을 적으면 그 규칙의 모든 알림이 적은 심각도로 나옵니다. 예를 들어 `function-complexity` 를 `"warning"` 으로 적으면 복잡도가 20을 넘어도 `error` 가 아니라 `warning` 입니다. 값에 따라 나뉘는 기본 심각도를 그대로 쓰려면 `function-complexity` 와 `empty-block` 을 적지 마세요.

### 명령줄 실행

```bash
# Lint 실행
kingsejong lint myfile.ksj

# 여러 파일 검사
kingsejong lint src/*.ksj

# 설정 파일 지정
kingsejong lint --config .ksjlint.json myfile.ksj
```

오류 등급 이슈가 하나라도 있으면 종료 코드 1, 경고만 있으면 0 입니다. 자동 수정(`--fix`)은 없습니다.

### 편집기(LSP)에서 보기

언어 서버(`kingsejong --lsp`)는 구문 오류가 없는 문서에 같은 규칙을 돌려 결과를 진단으로 보냅니다. VS Code 확장에서는 경고 밑줄로 보이며, 출처는 `kingsejong-lint`, 코드는 규칙 이름(`unused-variable` 등)입니다. 구문 오류가 있는 동안에는 구문 진단만 나옵니다.

- 설정 파일은 문서가 있는 디렉터리부터 상위로 올라가며 찾은 첫 `.ksjlint.json` 이고, 없으면 기본 설정입니다. 문서를 열거나 고칠 때마다 다시 읽고, VS Code 확장은 `.ksjlint.json` 이 바뀌면 서버에 알려(`workspace/didChangeWatchedFiles`) 열린 문서를 바로 다시 검사합니다.
- 편집기에서 린터 결과를 끄려면 VS Code 설정 `kingsejong.lint.enable` 을 `false` 로 둡니다(재시작 없이 반영). 다른 LSP 클라이언트는 `initializationOptions` 또는 `workspace/didChangeConfiguration` 의 `settings.kingsejong` 에 `{"lint": {"enable": false}}` 를 넘깁니다.

### CI/CD 통합

#### GitHub Actions

```yaml
name: Lint

on: [push, pull_request]

jobs:
  lint:
    runs-on: ubuntu-latest
    steps:
      - uses: actions/checkout@v2
      - name: Run KingSejong Linter
        run: |
          kingsejong lint src/*.ksj
```

#### Pre-commit Hook

`.git/hooks/pre-commit`:
```bash
#!/bin/bash

echo "Running KingSejong Linter..."
kingsejong lint src/*.ksj

if [ $? -ne 0 ]; then
    echo "Linting failed. Please fix the issues before committing."
    exit 1
fi
```

---

## 커스텀 규칙 작성

### 규칙 템플릿

새 규칙을 작성하려면 다음 템플릿을 사용하세요:

**src/linter/rules/MyCustomRule.h**:
```cpp
#pragma once

#include "linter/Rule.h"

namespace kingsejong {
namespace linter {
namespace rules {

class MyCustomRule : public Rule
{
public:
    MyCustomRule() : Rule("my-custom-rule", "동안 반복문 사용") {}

    void analyze(ast::Program* program) override;

protected:
    // 필요한 on* 훅만 재정의한다. 훅 목록은 src/linter/Rule.h 에 있다
    void onWhileStatement(ast::WhileStatement* stmt) override;
};

} // namespace rules
} // namespace linter
} // namespace kingsejong
```

**src/linter/rules/MyCustomRule.cpp**:
```cpp
#include "linter/rules/MyCustomRule.h"
#include "linter/Linter.h"

namespace kingsejong {
namespace linter {
namespace rules {

void MyCustomRule::analyze(ast::Program* program)
{
    if (!program) return;

    // 최상위 문장마다 순회를 시작하면 안쪽 노드의 훅까지 불린다
    for (const auto& stmt : program->statements())
    {
        visitStatement(stmt.get());
    }
}

void MyCustomRule::onWhileStatement(ast::WhileStatement* stmt)
{
    // 문제 발견 시 보고
    reportIssue(
        "동안 반복문입니다",
        IssueSeverity::HINT,
        stmt->location().line,
        stmt->location().column
    );
}

} // namespace rules
} // namespace linter
} // namespace kingsejong
```

### 규칙 등록

**src/linter/Linter.cpp**에 규칙을 등록합니다:

```cpp
#include "linter/rules/MyCustomRule.h"

void Linter::addDefaultRules()
{
    // ... 기존 규칙들 ...
    addRule(std::make_unique<rules::MyCustomRule>());
}
```

`CMakeLists.txt` 의 `LIB_SOURCES` 에 새 `.cpp` 를 추가해야 빌드됩니다.

---

## 규칙 우선순위

1. **error**: 즉시 수정 필요
2. **warning**: 가능한 빨리 수정
3. **hint**: 시간 날 때 개선

---

## 규칙 비활성화

규칙을 끄려면 `.ksjlint.json` 에서 그 규칙을 `"off"` 로 둡니다:

```json
{
  "rules": {
    "no-magic-number": "off"
  }
}
```

한 줄만 끄는 주석은 지원하지 않는다.

---

## 추가 자료

- [Linter 소스 코드](../src/linter/)
- [규칙 구현 예제](../src/linter/rules/)
- [설정 가이드](./CONFIG_GUIDE.md)

---

**작성자**: KingSejong Team
**피드백**: https://github.com/kingsejong-lang/kingsejong-lang/issues
