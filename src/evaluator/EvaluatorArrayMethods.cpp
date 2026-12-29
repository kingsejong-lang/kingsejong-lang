/**
 * @file EvaluatorArrayMethods.cpp
 * @brief 평가기의 조사 식: 배열 메서드, 변환, 슬라이스
 */

#include "evaluator/Evaluator.h"
#include "evaluator/Builtin.h"
#include "common/UTF8Utils.h"
#include "lexer/JosaRecognizer.h"
#include <algorithm>

namespace kingsejong {
namespace evaluator {

Value Evaluator::sliceValue(const Value& container, const Value& startValue, const Value& endValue,
                            bool startInclusive, bool endInclusive, const Value* step)
{
    // 문자열은 글자 배열로 잘라 다시 잇는다 (음수 인덱스·step 규칙이 배열과 같다)
    if (container.isString())
    {
        const std::string& str = container.asString();
        std::vector<Value> chars;
        for (size_t i = 0; i < str.size();)
        {
            size_t len = std::min(common::getUTF8CharLength(static_cast<unsigned char>(str[i])), str.size() - i);
            chars.push_back(Value::createString(str.substr(i, len)));
            i += len;
        }
        Value sliced = sliceValue(Value::createArray(chars), startValue, endValue, startInclusive, endInclusive, step);
        std::string joined;
        for (const auto& ch : sliced.asArray())
        {
            joined += ch.asString();
        }
        return Value::createString(joined);
    }

    if (!container.isArray())
    {
        throwNotIndexable(container);
    }
    const std::vector<Value>& arr = container.asArray();

    if (!startValue.isInteger())
    {
        throw std::runtime_error("슬라이싱 시작 인덱스는 정수여야 합니다");
    }
    if (!endValue.isInteger())
    {
        throw std::runtime_error("슬라이싱 끝 인덱스는 정수여야 합니다");
    }

    int64_t startIdx = startValue.asInteger();
    int64_t endIdx = endValue.asInteger();

    // 음수 인덱스 처리 (Python 스타일)
    if (startIdx < 0)
    {
        startIdx = static_cast<int64_t>(arr.size()) + startIdx;
    }
    if (endIdx < 0)
    {
        endIdx = static_cast<int64_t>(arr.size()) + endIdx;
    }

    // startInclusive/endInclusive 처리
    if (!startInclusive)
    {
        startIdx++; // "초과"는 다음 인덱스부터
    }
    if (!endInclusive)
    {
        endIdx--; // "미만"은 이전 인덱스까지
    }

    // 범위 검사
    if (startIdx < 0) startIdx = 0;
    if (endIdx >= static_cast<int64_t>(arr.size()))
    {
        endIdx = static_cast<int64_t>(arr.size()) - 1;
    }

    // 빈 슬라이스 처리
    if (startIdx > endIdx)
    {
        return Value::createArray({});
    }

    // Phase 7.2: Step 값 처리
    int64_t stepValue = 1; // 기본값은 1
    if (step)
    {
        if (!step->isInteger())
        {
            throw std::runtime_error("슬라이싱 step 값은 정수여야 합니다");
        }
        stepValue = step->asInteger();
        if (stepValue <= 0)
        {
            throw std::runtime_error("슬라이싱 step 값은 양수여야 합니다");
        }
    }

    // 슬라이싱 수행 (step 적용)
    std::vector<Value> sliced;
    for (int64_t i = startIdx; i <= endIdx; i += stepValue)
    {
        sliced.push_back(arr[static_cast<size_t>(i)]);
    }

    return Value::createArray(sliced);
}

Value Evaluator::evalJosaExpression(ast::JosaExpression* expr)
{
    // 객체 평가
    Value object = eval(const_cast<ast::Expression*>(expr->object()));

    // 1. '의' 는 소유격: 클래스 인스턴스의 필드나 사전의 키를 읽는다 ("사용자의 이름")
    if (expr->josaType() == lexer::JosaRecognizer::JosaType::UI)
    {
        if (auto* member = ast::node_cast<ast::Identifier>(expr->method()))
        {
            return applyJosaMethod(object, expr->josaType(), member->name(), false, {}, env_);
        }
    }

    // 2. 변환 관용구: "값을 문자열로 변환한다" 는 "문자열(값)". 로/으로 뒤의 이름이 함수(내장·사용자)면
    //    그 함수에 값을 넘긴다. 동사는 변환한다/바꾼다.
    if (auto* inner = ast::node_cast<ast::JosaExpression>(expr->method()))
    {
        auto* verb = ast::node_cast<ast::Identifier>(inner->method());
        auto* target = ast::node_cast<ast::Identifier>(inner->object());
        if (inner->josaType() == lexer::JosaRecognizer::JosaType::RO_EURO && verb && target &&
            (verb->name() == "변환한다" || verb->name() == "바꾼다"))
        {
            return convertWith(object, target->name(), env_);
        }
    }

    // 3·4. 메서드 이름과 인자를 뽑아 공용 규칙에 맡긴다 (함수 호출 또는 배열 메서드)
    std::string name;
    bool isCall = false;
    std::vector<Value> args;
    if (auto* call = ast::node_cast<ast::CallExpression>(expr->method()))
    {
        isCall = true;
        if (auto* fn = ast::node_cast<ast::Identifier>(call->function()))
        {
            name = fn->name();
            for (const auto& arg : call->arguments())
            {
                args.push_back(eval(const_cast<ast::Expression*>(arg.get())));
            }
        }
    }
    else if (auto* ident = ast::node_cast<ast::Identifier>(expr->method()))
    {
        name = ident->name();
    }
    return applyJosaMethod(object, expr->josaType(), name, isCall, args, env_);
}

Value Evaluator::convertWith(const Value& object, const std::string& name, const std::shared_ptr<Environment>& env)
{
    if (env->existsInChain(name) || Builtin::hasBuiltin(name))
    {
        Value callee = env->existsInChain(name) ? env->get(name) : Builtin::getBuiltin(name);
        return invokeFunction(callee, {object}, name);
    }
    throw error::NameError(
        "'" + name + "' 로 변환하는 함수가 없습니다.\n"
        "해결 방법: 문자열, 정수, 실수 중 하나이거나 정의한 함수 이름을 쓰세요."
    );
}

Value Evaluator::applyJosaMethod(const Value& object, lexer::JosaRecognizer::JosaType josa,
                                 const std::string& name, bool isCall, const std::vector<Value>& args,
                                 const std::shared_ptr<Environment>& env)
{
    // 1. '의' 소유격 (메서드가 식별자일 때): 클래스 인스턴스의 필드나 사전의 키
    if (josa == lexer::JosaRecognizer::JosaType::UI && !isCall && !name.empty())
    {
        if (object.isClassInstance())
        {
            return object.asClassInstance()->getField(name);
        }
        if (object.isDictionary())
        {
            const auto& dict = object.asDictionary();
            auto it = dict.find(name);
            if (it == dict.end())
            {
                throw error::NameError(
                    "사전에 '" + name + "' 키가 없습니다.\n" +
                    "해결 방법: 키 이름을 확인하세요."
                );
            }
            return it->second;
        }
        throw error::TypeError(
            "'의'는 클래스 인스턴스나 사전의 멤버를 읽을 때 쓸 수 있습니다: " + object.toString() + "\n" +
            "해결 방법: 배열 메서드에는 을/를 을 쓰세요."
        );
    }

    // 3. 메서드 이름이 사용자 함수나 내장 함수이면 객체를 첫 인자로 넘겨 호출한다
    //    ("x를 f(a)" 는 "f(x, a)", "값을 출력" 은 "출력(값)")
    if (!name.empty() && (env->existsInChain(name) || Builtin::hasBuiltin(name)))
    {
        Value callee = env->existsInChain(name) ? env->get(name) : Builtin::getBuiltin(name);
        std::vector<Value> callArgs;
        callArgs.reserve(args.size() + 1);
        callArgs.push_back(object);
        callArgs.insert(callArgs.end(), args.begin(), args.end());
        return invokeFunction(callee, callArgs, name);
    }

    // 4. 내장 배열 메서드 (걸러낸다, 변환한다, 축약한다, 찾다, 정렬한다[(비교 함수)], 역순으로_나열한다)
    if (!object.isArray())
    {
        throw error::TypeError(
            std::string("조사 표현식은 현재 배열에만 사용할 수 있습니다.\n") +
            "해결 방법: 배열 값에 메서드를 적용하세요."
        );
    }

    const auto& arr = object.asArray();

    // 메서드가 호출형인 경우 (함수형 메서드)
    if (isCall)
    {
        if (name.empty())
        {
            throw error::TypeError(
                std::string("조사 표현식의 메서드 호출에서 함수 이름을 식별할 수 없습니다.\n") +
                "해결 방법: 메서드 이름을 확인하세요."
            );
        }

        // 덧붙인다(값, ...): 원본 배열의 끝에 제자리에서 붙이고 그 배열을 돌려준다 (평균 O(1)).
        // 배열은 공유되므로 같은 배열을 가리키는 모든 변수에 보인다. 원본을 두는 것은 추가(배열, 값)
        if (name == "덧붙인다" || name == "덧붙이고")
        {
            if (args.empty())
            {
                throw error::ArgumentError(
                    "'덧붙인다' 메서드는 붙일 값이 1개 이상 필요합니다.\n"
                    "해결 방법: 배열에 덧붙인다(값) 형태로 작성하세요.");
            }
            Value target = object;  // 같은 저장소를 가리키는 사본
            auto& elements = target.asArray();
            elements.insert(elements.end(), args.begin(), args.end());
            return target;
        }

        // 콜백 하나를 받는 메서드의 인자 검사
        auto requireCallback = [&](const char* method, const char* example, size_t paramCount) {
            if (args.size() != 1)
            {
                throw error::ArgumentError(
                    std::string("'") + method + "' 메서드는 정확히 1개의 인자(" + example + ")가 필요합니다.\n" +
                    "해결 방법: " + example + "를 전달하세요."
                );
            }
            if (!args[0].isFunction())
            {
                throw error::TypeError(
                    std::string("'") + method + "' 메서드의 인자는 함수여야 합니다.\n" +
                    "해결 방법: 함수 리터럴을 전달하세요."
                );
            }
            if (args[0].asFunction()->parameters().size() != paramCount)
            {
                throw error::ArgumentError(
                    std::string("'") + method + "' 메서드의 " + example + "는 정확히 " + std::to_string(paramCount) +
                    "개의 매개변수가 필요합니다.\n" +
                    "해결 방법: " + (paramCount == 2 ? "함수(a, b)" : "함수(x)") + " { ... } 형태로 작성하세요."
                );
            }
        };

        // 걸러낸다 (filter)
        if (name == "걸러낸다" || name == "걸러내고")
        {
            requireCallback("걸러낸다", "조건 함수", 1);
            std::vector<Value> filtered;
            for (const auto& item : arr)
            {
                if (runCallback(args[0], {item}).isTruthy())
                {
                    filtered.push_back(item);
                }
            }
            return Value::createArray(filtered);
        }

        // 변환한다 (map)
        if (name == "변환한다" || name == "변환하고")
        {
            requireCallback("변환한다", "변환 함수", 1);
            std::vector<Value> mapped;
            for (const auto& item : arr)
            {
                mapped.push_back(runCallback(args[0], {item}));
            }
            return Value::createArray(mapped);
        }

        // 축약한다 (reduce)
        if (name == "축약한다" || name == "축약하고")
        {
            if (args.size() != 2)
            {
                throw error::ArgumentError(
                    std::string("'축약한다' 메서드는 정확히 2개의 인자(초기값, 축약 함수)가 필요합니다.\n") +
                    "해결 방법: 축약한다(0, 함수(누적, 현재) { 반환 누적 + 현재 })"
                );
            }
            if (!args[1].isFunction())
            {
                throw error::TypeError(
                    std::string("'축약한다' 메서드의 두 번째 인자는 함수여야 합니다.\n") +
                    "해결 방법: 함수 리터럴을 전달하세요."
                );
            }
            if (args[1].asFunction()->parameters().size() != 2)
            {
                throw error::ArgumentError(
                    std::string("'축약한다' 메서드의 축약 함수는 정확히 2개의 매개변수가 필요합니다.\n") +
                    "해결 방법: 함수(누적, 현재) { ... } 형태로 작성하세요."
                );
            }
            Value accumulator = args[0];
            for (const auto& item : arr)
            {
                accumulator = runCallback(args[1], {accumulator, item});
            }
            return accumulator;
        }

        // 찾다 (find)
        if (name == "찾다" || name == "찾고")
        {
            requireCallback("찾다", "조건 함수", 1);
            for (const auto& item : arr)
            {
                if (runCallback(args[0], {item}).isTruthy())
                {
                    return item;
                }
            }
            // 찾지 못한 경우 null 반환
            return Value::createNull();
        }

        // 정렬한다(비교 함수) (qsort): 비교 함수가 음수를 돌려주면 a 를 b 앞에 둔다
        if (name == "정렬한다" || name == "정렬하고")
        {
            requireCallback("정렬한다", "비교 함수", 2);
            const Value& comparator = args[0];
            auto comesFirst = [&comparator](const Value& a, const Value& b) {
                Value order = runCallback(comparator, {a, b});
                if (order.isInteger()) return order.asInteger() < 0;
                if (order.isFloat()) return order.asFloat() < 0.0;
                throw error::TypeError(
                    "'정렬한다' 의 비교 함수는 수를 돌려줘야 합니다: " + order.toString() + "\n" +
                    "해결 방법: a 가 앞이면 음수, 뒤면 양수, 같으면 0 을 반환하세요. 예: 함수(a, b) { 반환 a - b }");
            };
            // 직접 짠 병합 정렬(안정 정렬): 비교 결과가 0 인 요소는 원래 순서를 지킨다.
            // std::sort·stable_sort 는 비교 함수가 엄격 약순서라고 가정해서, 일관되지 않은 사용자 비교 함수를
            // 받으면 정의되지 않은 동작이고 MSVC 디버그 STL 은 프로세스를 끝낸다. 병합 정렬은 비교 결과와
            // 상관없이 각 요소를 정확히 한 번씩 옮기므로 요소를 잃거나 배열 밖을 읽지 않는다.
            std::vector<Value> sorted = arr;
            std::vector<Value> buffer(sorted.size());
            for (size_t width = 1; width < sorted.size(); width *= 2)
            {
                for (size_t lo = 0; lo < sorted.size(); lo += 2 * width)
                {
                    size_t mid = std::min(lo + width, sorted.size());
                    size_t hi = std::min(lo + 2 * width, sorted.size());
                    size_t i = lo, j = mid, k = lo;
                    while (i < mid && j < hi)
                    {
                        // 오른쪽이 앞서야 할 때만 오른쪽을 먼저 둔다 (같으면 왼쪽: 안정성)
                        buffer[k++] = comesFirst(sorted[j], sorted[i]) ? sorted[j++] : sorted[i++];
                    }
                    while (i < mid) buffer[k++] = sorted[i++];
                    while (j < hi) buffer[k++] = sorted[j++];
                }
                sorted.swap(buffer);
            }
            return Value::createArray(sorted);
        }

        throw error::NameError(
            "알 수 없는 배열 메서드 '" + name + "'입니다.\n" +
            "해결 방법: 지원되는 메서드는 '걸러낸다', '변환한다', '축약한다', '찾다', '정렬한다' 등입니다."
        );
    }

    // 메서드가 식별자인 경우 (기본 메서드)
    if (name.empty())
    {
        throw error::TypeError(
            std::string("조사 표현식의 메서드는 식별자 또는 메서드 호출이어야 합니다.\n") +
            "해결 방법: 메서드 이름을 확인하세요."
        );
    }

    // 정렬 메서드
    if (name == "정렬한다" || name == "정렬하고")
    {
        std::vector<Value> sorted = arr;
        std::sort(sorted.begin(), sorted.end(), [](const Value& a, const Value& b) {
            return a.lessThan(b);
        });
        return Value::createArray(sorted);
    }

    // 역순 메서드
    if (name == "역순으로_나열한다" || name == "역순으로_나열하고")
    {
        std::vector<Value> reversed = arr;
        std::reverse(reversed.begin(), reversed.end());
        return Value::createArray(reversed);
    }

    // 메서드를 찾을 수 없음
    throw error::NameError(
        "배열에 대한 메서드 '" + name + "'" + lexer::JosaRecognizer::selectOrBoth(name, lexer::JosaRecognizer::JosaType::EUL_REUL) + " 찾을 수 없습니다.\n" +
        "해결 방법: 지원되는 메서드는 '정렬한다', '역순으로_나열한다', '걸러낸다', '변환한다' 등입니다."
    );
}

} // namespace evaluator
} // namespace kingsejong
