#pragma once

/**
 * @file EvaluatorScopes.h
 * @brief 평가기의 구현 파일들이 함께 쓰는 내부 도움 타입
 */

namespace kingsejong {
namespace evaluator {

/// 함수 본문은 바깥 반복문을 보지 않는다. 들어가며 0 으로 두고 나오며 되돌린다
struct FunctionLoopScope
{
    int& depth;
    int saved;
    explicit FunctionLoopScope(int& d) : depth(d), saved(d) { depth = 0; }
    ~FunctionLoopScope() { depth = saved; }
};

} // namespace evaluator
} // namespace kingsejong
