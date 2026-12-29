#pragma once

/**
 * @file ContainerStorage.h
 * @brief 배열·딕셔너리의 저장 형식과, 깊이 중첩된 값을 재귀 없이 해제하는 도구
 */

#include "runtime/Value.h"
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace kingsejong {
namespace evaluator {

/**
 * @class DeferredRelease
 * @brief 소멸자가 자식을 스레드별 목록에 넘긴다. 목록을 연 소멸자가 빌 때까지 하나씩 해제한다
 *
 * 값과 환경은 shared_ptr 로 이어져 있어, 소멸자가 자식의 소멸자를 그대로 부르면 중첩 깊이만큼
 * 네이티브 스택을 쓴다. 자식을 쥔 형식의 소멸자는 본문에서 이 객체를 하나 만들고 자식을 모두
 * take() 로 넘긴다. 목록이 열려 있는 동안 불린 소멸자는 목록에 넣기만 하므로 스택은 깊이와
 * 관계없이 일정하다.
 */
class DeferredRelease
{
public:
    /// 이 스레드에 열린 목록이 없으면 연다
    DeferredRelease() noexcept;

    /// 목록을 연 쪽이면 빌 때까지 하나씩 해제하고 닫는다
    ~DeferredRelease();

    DeferredRelease(const DeferredRelease&) = delete;
    DeferredRelease& operator=(const DeferredRelease&) = delete;

    /// 값이 다른 값을 담을 수 있는 객체를 쥐고 있으면 그 몫을 놓는다. 원시 값이면 아무 일도 하지 않는다
    void take(Value& child) noexcept;

    /**
     * @brief 자식의 몫을 놓는다. 마지막 주인이면 목록으로 옮기고, 아니면 개수만 줄인다
     *
     * 주인이 더 있다고 그냥 두면 안 된다. 한 컨테이너가 같은 자식을 두 번 담으면 두 번 다 개수가
     * 2 라서 건너뛰고, 뒤이어 요소가 사라질 때 재귀한다.
     */
    template <typename T>
    void take(std::shared_ptr<T>& child) noexcept
    {
        if (child.use_count() > 1)
        {
            child.reset();
        }
        else if (child)
        {
            if (std::shared_ptr<void>* slot = newSlot())
            {
                *slot = std::move(child);
            }
        }
    }

private:
    using List = std::vector<std::shared_ptr<void>>;

    /// 이 스레드에 열려 있는 목록. 없으면 nullptr
    static List*& openList() noexcept;

    /// 열린 목록 끝에 빈 자리를 만든다. 메모리가 모자라면 nullptr (자식은 주인이 사라질 때 재귀로 해제된다)
    static std::shared_ptr<void>* newSlot() noexcept;

    List list_;     ///< 이 객체가 목록을 열었을 때만 쓴다
    bool isOwner_;  ///< 이 객체가 목록을 열었는지
};

/// 배열의 저장 형식. Value 는 std::vector<Value> 로 다루고, 소멸자만 다르다
struct ArrayStorage : std::vector<Value>
{
    using std::vector<Value>::vector;
    explicit ArrayStorage(std::vector<Value> elements);
    ~ArrayStorage();
};

/// 딕셔너리의 저장 형식. Value 는 std::unordered_map 으로 다루고, 소멸자만 다르다
struct DictStorage : std::unordered_map<std::string, Value>
{
    using std::unordered_map<std::string, Value>::unordered_map;
    explicit DictStorage(std::unordered_map<std::string, Value> entries);
    ~DictStorage();
};

} // namespace evaluator
} // namespace kingsejong
