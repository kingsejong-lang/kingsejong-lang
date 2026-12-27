/**
 * @file ContainerText.cpp
 * @brief 배열·딕셔너리·프로미스의 문자열 표현 구현
 */

#include "runtime/ContainerText.h"
#include "runtime/Value.h"
#include <algorithm>
#include <unordered_set>
#include <utility>
#include <vector>

namespace kingsejong {
namespace evaluator {

namespace
{
/// 여는 순서대로 쌓은 컨테이너를 하나씩 이어 쓴다
class ContainerWriter
{
public:
    std::string write(const Value& root)
    {
        append(root);
        while (!frames_.empty())
        {
            step();
        }
        return std::move(text_);
    }

private:
    using Entry = std::pair<const std::string, Value>;

    /// 쓰는 중인 컨테이너. 세 포인터 가운데 하나만 채운다
    struct Frame
    {
        const std::vector<Value>* array = nullptr;
        const std::unordered_map<std::string, Value>* dict = nullptr;
        const Promise* promise = nullptr;
        std::vector<const Entry*> entries;  ///< 딕셔너리의 항목 (키 순)
        size_t next = 0;                    ///< 다음에 쓸 요소 번호

        const void* address() const
        {
            if (array) return array;
            if (dict) return dict;
            return promise;
        }

        size_t size() const
        {
            if (array) return array->size();
            if (dict) return entries.size();
            return 1;
        }
    };

    std::string text_;
    std::vector<Frame> frames_;
    std::unordered_set<const void*> open_;  ///< 열려 있는 컨테이너의 주소

    /// 값을 이어 쓴다. 컨테이너면 여는 글자만 쓰고 프레임을 쌓는다
    void append(const Value& value)
    {
        if (value.isArray())
        {
            Frame frame;
            frame.array = &value.asArray();
            open(std::move(frame), "[", "[...]");
        }
        else if (value.isDictionary())
        {
            Frame frame;
            frame.dict = &value.asDictionary();
            open(std::move(frame), "{", "{...}");
        }
        else if (value.isPromise() && value.asPromise()->isSettled())
        {
            // 바깥 컨테이너가 이 Promise 를 쥐고 있으므로 주소만 잡아도 된다
            Frame frame;
            frame.promise = value.asPromise().get();
            const bool isFulfilled = frame.promise->state() == Promise::State::FULFILLED;
            open(std::move(frame), isFulfilled ? "프로미스<이행됨: " : "프로미스<거부됨: ", "프로미스<...>");
        }
        else
        {
            text_ += value.toString();
        }
    }

    void open(Frame frame, const char* opening, const char* abbreviated)
    {
        if (!open_.insert(frame.address()).second)
        {
            text_ += abbreviated;
            return;
        }
        if (frame.dict)
        {
            // unordered_map 의 순회 순서는 플랫폼마다 다르다. 출력은 키 순으로 고정한다.
            frame.entries.reserve(frame.dict->size());
            for (const Entry& entry : *frame.dict)
            {
                frame.entries.push_back(&entry);
            }
            std::sort(frame.entries.begin(), frame.entries.end(),
                      [](const Entry* a, const Entry* b) { return a->first < b->first; });
        }
        text_ += opening;
        frames_.push_back(std::move(frame));
    }

    /// 맨 위 컨테이너의 다음 요소를 쓰거나, 다 썼으면 닫는다
    void step()
    {
        Frame& frame = frames_.back();
        if (frame.next == frame.size())
        {
            text_ += frame.array ? "]" : frame.dict ? "}" : ">";
            open_.erase(frame.address());
            frames_.pop_back();
            return;
        }
        const size_t index = frame.next++;
        if (index > 0)
        {
            text_ += ", ";
        }
        // append 가 frames_ 를 늘리면 frame 이 무효가 되므로 그 뒤로는 쓰지 않는다
        if (frame.array)
        {
            append((*frame.array)[index]);
        }
        else if (frame.dict)
        {
            const Entry* entry = frame.entries[index];
            text_ += "\"" + entry->first + "\": ";
            append(entry->second);
        }
        else
        {
            append(frame.promise->value());
        }
    }
};
} // namespace

std::string containerText(const Value& root)
{
    return ContainerWriter().write(root);
}

} // namespace evaluator
} // namespace kingsejong
