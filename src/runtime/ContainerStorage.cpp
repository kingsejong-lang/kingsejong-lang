/**
 * @file ContainerStorage.cpp
 * @brief 배열·딕셔너리의 저장 형식과 재귀 없는 해제 구현
 */

#include "runtime/ContainerStorage.h"
#include <new>
#include <utility>
#include <variant>

namespace kingsejong {
namespace evaluator {

// ============================================================================
// DeferredRelease
// ============================================================================

DeferredRelease::List*& DeferredRelease::openList() noexcept
{
    // 포인터 하나뿐이라 정적 객체가 프로그램 종료 때 값을 해제해도 소멸 순서 문제가 없다
    static thread_local List* list = nullptr;
    return list;
}

DeferredRelease::DeferredRelease() noexcept
    : isOwner_(false)
{
    List*& open = openList();
    if (open == nullptr)
    {
        open = &list_;
        isOwner_ = true;
    }
}

DeferredRelease::~DeferredRelease()
{
    if (!isOwner_)
    {
        return;
    }
    while (!list_.empty())
    {
        // 목록에서 먼저 꺼낸다. 해제하는 동안 불린 소멸자가 목록을 늘린다
        std::shared_ptr<void> next = std::move(list_.back());
        list_.pop_back();
    }
    openList() = nullptr;
}

std::shared_ptr<void>* DeferredRelease::newSlot() noexcept
{
    try
    {
        return &openList()->emplace_back();
    }
    catch (const std::bad_alloc&)
    {
        return nullptr;
    }
}

void DeferredRelease::take(Value& child) noexcept
{
    switch (child.type_)
    {
        case types::TypeKind::ARRAY:
            take(std::get<std::shared_ptr<std::vector<Value>>>(child.data_));
            break;
        case types::TypeKind::DICTIONARY:
            take(std::get<std::shared_ptr<std::unordered_map<std::string, Value>>>(child.data_));
            break;
        case types::TypeKind::CLASS:
            take(std::get<std::shared_ptr<ClassInstance>>(child.data_));
            break;
        case types::TypeKind::PROMISE:
            take(std::get<std::shared_ptr<Promise>>(child.data_));
            break;
        case types::TypeKind::FUNCTION:
            take(std::get<std::shared_ptr<Function>>(child.data_));
            break;
        default:
            break;
    }
}

// ============================================================================
// 저장 형식
// ============================================================================

ArrayStorage::ArrayStorage(std::vector<Value> elements)
    : std::vector<Value>(std::move(elements))
{
}

ArrayStorage::~ArrayStorage()
{
    DeferredRelease release;
    for (Value& element : *this)
    {
        release.take(element);
    }
}

DictStorage::DictStorage(std::unordered_map<std::string, Value> entries)
    : std::unordered_map<std::string, Value>(std::move(entries))
{
}

DictStorage::~DictStorage()
{
    DeferredRelease release;
    for (auto& [key, value] : *this)
    {
        release.take(value);
    }
}

} // namespace evaluator
} // namespace kingsejong
