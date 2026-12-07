/**
 * @file DomainSchema.cpp
 * @brief Implementation of domain ontology, unit mapping, and compound case-frame registry.
 * @author KingSejong Team
 * @date 2026-12-02
 */

#include "korean_ir/DomainSchema.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

template <typename JsonType>
std::vector<std::string> parseStringArray(const JsonType& value, const std::string& context)
{
    if (!value.is_array())
    {
        throw std::runtime_error(context + " must be a JSON array");
    }
    std::vector<std::string> result;
    result.reserve(value.size());
    for (const auto& elem : value)
    {
        if (!elem.is_string())
        {
            throw std::runtime_error(context + " elements must be strings");
        }
        result.push_back(elem.template get<std::string>());
    }
    return result;
}

template <typename JsonType>
std::string parseRequiredString(const JsonType& obj, const char* key, const std::string& context)
{
    if (!obj.contains(key) || !obj.at(key).is_string())
    {
        throw std::runtime_error(context + " requires string field '" + key + "'");
    }
    return obj.at(key).template get<std::string>();
}

template <typename JsonType>
std::string parseOptionalString(
    const JsonType& obj,
    const char* key,
    const std::string& defaultValue,
    const std::string& context)
{
    if (!obj.contains(key) || obj.at(key).is_null())
    {
        return defaultValue;
    }
    if (!obj.at(key).is_string())
    {
        throw std::runtime_error(context + " field '" + key + "' must be a string");
    }
    return obj.at(key).template get<std::string>();
}

template <typename JsonType>
bool parseOptionalBool(
    const JsonType& obj,
    const char* key,
    bool defaultValue,
    const std::string& context)
{
    if (!obj.contains(key) || obj.at(key).is_null())
    {
        return defaultValue;
    }
    if (!obj.at(key).is_boolean())
    {
        throw std::runtime_error(context + " field '" + key + "' must be a boolean");
    }
    return obj.at(key).template get<bool>();
}

bool isCorePrivilegedVerb(const std::string& verb)
{
    static constexpr std::array<std::string_view, 6> kCorePrivilegedVerbs = {
        "삭제하다", "저장하다", "중단하다", "종료하다", "삭제", "쓰기"
    };
    return std::find(kCorePrivilegedVerbs.begin(), kCorePrivilegedVerbs.end(), verb) !=
           kCorePrivilegedVerbs.end();
}

template <typename JsonType>
void parseSchemaObject(
    const JsonType& j,
    std::map<std::string, kingsejong::korean_ir::EntityDef>& entities,
    std::map<std::string, std::string>& unitToAttr,
    std::map<std::string, std::vector<std::string>>& ambiguousAttrs,
    std::vector<kingsejong::korean_ir::CompoundFrame>& frames)
{
    if (!j.is_object())
    {
        throw std::runtime_error("Domain schema root must be a JSON object");
    }

    if (j.contains("entities") && !j.at("entities").is_null())
    {
        const auto& entitiesJson = j.at("entities");
        if (!entitiesJson.is_object())
        {
            throw std::runtime_error("Domain schema field 'entities' must be a JSON object");
        }
        for (const auto& entry : entitiesJson.items())
        {
            const std::string& name = entry.key();
            const auto& val = entry.value();
            const std::string ctx = "Entity '" + name + "'";
            if (!val.is_object())
            {
                throw std::runtime_error(ctx + " definition must be a JSON object");
            }
            kingsejong::korean_ir::EntityDef def;
            def.type = parseRequiredString(val, "type", ctx);
            def.element = parseOptionalString(val, "element", "", ctx);
            if (val.contains("attrs") && !val.at("attrs").is_null())
            {
                def.attrs = parseStringArray(val.at("attrs"), ctx + " field 'attrs'");
            }
            entities.emplace(name, std::move(def));
        }
    }

    if (j.contains("unit_to_attr") && !j.at("unit_to_attr").is_null())
    {
        const auto& unitsJson = j.at("unit_to_attr");
        if (!unitsJson.is_object())
        {
            throw std::runtime_error("Domain schema field 'unit_to_attr' must be a JSON object");
        }
        for (const auto& entry : unitsJson.items())
        {
            if (!entry.value().is_string())
            {
                throw std::runtime_error("Unit mapping for '" + entry.key() + "' must be a string");
            }
            unitToAttr.emplace(entry.key(), entry.value().template get<std::string>());
        }
    }

    if (j.contains("ambiguous_attrs") && !j.at("ambiguous_attrs").is_null())
    {
        const auto& ambJson = j.at("ambiguous_attrs");
        if (!ambJson.is_object())
        {
            throw std::runtime_error("Domain schema field 'ambiguous_attrs' must be a JSON object");
        }
        for (const auto& entry : ambJson.items())
        {
            ambiguousAttrs.emplace(
                entry.key(),
                parseStringArray(entry.value(), "Ambiguous attribute '" + entry.key() + "'"));
        }
    }

    if (j.contains("compound_frames") && !j.at("compound_frames").is_null())
    {
        const auto& framesJson = j.at("compound_frames");
        if (!framesJson.is_array())
        {
            throw std::runtime_error("Domain schema field 'compound_frames' must be a JSON array");
        }
        frames.reserve(framesJson.size());
        for (const auto& frameVal : framesJson)
        {
            if (!frameVal.is_object())
            {
                throw std::runtime_error("Compound frame entry must be a JSON object");
            }
            kingsejong::korean_ir::CompoundFrame frame;
            frame.id = parseRequiredString(frameVal, "id", "Compound frame");
            const std::string ctx = "Compound frame '" + frame.id + "'";
            frame.verb = parseRequiredString(frameVal, "verb", ctx);
            frame.objectHead = parseOptionalString(frameVal, "object_head", "*", ctx);
            frame.kind = parseOptionalString(frameVal, "kind", "call", ctx);
            frame.callTemplate = parseOptionalString(frameVal, "call", "", ctx);
            frame.privileged = parseOptionalBool(frameVal, "privileged", false, ctx);

            if (frameVal.contains("steps") && !frameVal.at("steps").is_null())
            {
                frame.steps = parseStringArray(frameVal.at("steps"), ctx + " field 'steps'");
            }
            if (frameVal.contains("required") && !frameVal.at("required").is_null())
            {
                frame.requiredSlots = parseStringArray(frameVal.at("required"), ctx + " field 'required'");
            }
            if (frameVal.contains("slots") && !frameVal.at("slots").is_null())
            {
                const auto& slotsJson = frameVal.at("slots");
                if (!slotsJson.is_object())
                {
                    throw std::runtime_error(ctx + " field 'slots' must be a JSON object");
                }
                frame.slots.reserve(slotsJson.size());
                for (const auto& slotEntry : slotsJson.items())
                {
                    frame.slots.emplace_back(
                        slotEntry.key(),
                        parseStringArray(slotEntry.value(), ctx + " slot '" + slotEntry.key() + "'"));
                }
            }
            if (frameVal.contains("slot_types") && !frameVal.at("slot_types").is_null())
            {
                const auto& slotTypesJson = frameVal.at("slot_types");
                if (!slotTypesJson.is_object())
                {
                    throw std::runtime_error(ctx + " field 'slot_types' must be a JSON object");
                }
                for (const auto& typeEntry : slotTypesJson.items())
                {
                    if (!typeEntry.value().is_string())
                    {
                        throw std::runtime_error(
                            ctx + " slot_types entry '" + typeEntry.key() + "' must be a string");
                    }
                    frame.slotTypes.emplace(
                        typeEntry.key(),
                        typeEntry.value().template get<std::string>());
                }
            }

            frames.push_back(std::move(frame));
        }
    }
}

} // namespace

namespace kingsejong {
namespace korean_ir {

DomainSchema DomainSchema::loadFromFile(const std::string& path)
{
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open())
    {
        throw std::runtime_error("Failed to open domain schema file: " + path);
    }

    nlohmann::ordered_json parsed;
    try
    {
        parsed = nlohmann::ordered_json::parse(ifs);
    }
    catch (const nlohmann::ordered_json::exception& e)
    {
        throw std::runtime_error("Invalid JSON in domain schema file '" + path + "': " + e.what());
    }

    DomainSchema schema;
    parseSchemaObject(parsed, schema.entities_, schema.unitToAttr_, schema.ambiguousAttrs_, schema.frames_);
    return schema;
}

DomainSchema DomainSchema::loadFromJson(const nlohmann::json& j)
{
    DomainSchema schema;
    parseSchemaObject(j, schema.entities_, schema.unitToAttr_, schema.ambiguousAttrs_, schema.frames_);
    return schema;
}

DomainSchema DomainSchema::loadMinimalEmbedded()
{
    DomainSchema schema;

    schema.entities_ = {
        {"철수", {"Person", "", {"사과", "국어시험", "수학시험", "점수", "이름"}}},
        {"영희", {"Person", "", {"사과", "국어시험", "점수", "이름"}}},
        {"학생", {"Person", "", {"이름", "점수", "국어시험", "학년"}}},
        {"국어시험", {"Exam", "", {"점수", "등급"}}},
        {"수학시험", {"Exam", "", {"점수", "등급"}}},
        {"시험", {"Exam", "", {"점수", "등급"}}},
        {"파일", {"File", "", {"경로", "크기", "내용", "줄"}}},
        {"로그파일", {"File", "", {"경로", "크기", "내용", "줄"}}},
        {"서버", {"Service", "", {"상태", "응답시간", "포트"}}},
        {"보고서", {"Document", "", {"제목", "내용", "작성자"}}},
        {"주문", {"Order", "", {"금액", "상태", "고객"}}},
        {"목록", {"Collection", "", {"길이", "합", "평균"}}},
        {"점수들", {"Collection", "", {"길이", "합", "평균"}}},
        {"학생들", {"Collection", "학생", {"길이"}}},
        {"모든_학생", {"Collection", "학생", {"길이"}}},
    };

    schema.unitToAttr_ = {
        {"점", "점수"},
        {"개", "개수"},
        {"초", "응답시간"},
        {"원", "금액"},
        {"명", "인원"},
    };

    schema.ambiguousAttrs_ = {
        {"시간", {"생성시간", "수정시간"}},
    };

    schema.frames_ = {
        {"state_possess", "가지다_보유", "*", "state_assign", "", {}, {},
         {{"owner", {"은", "는", "이", "가"}}, {"object", {"을", "를"}}}, {}, false},
        {"exam_receive_threshold", "받다", "*", "domain_threshold", "", {}, {},
         {{"agent", {"이", "가", "은", "는"}}, {"domain", {"에서"}}, {"threshold", {"을", "를"}}}, {}, false},
        {"receive_from_service", "받다", "*", "call", "응답_받기({source})", {},
         {"source", "target"},
         {{"source", {"으로부터", "로부터"}}, {"target", {"을", "를"}}},
         {{"source", "Service"}}, false},
        {"apply_transform", "적용하다", "*", "call", "{target}{target_eul} 변환한다({fn})", {},
         {"fn", "target"},
         {{"fn", {"을", "를"}}, {"target", {"에"}}}, {}, false},
        {"buy_for_group", "사다", "햄버거", "workflow_protocol", "",
         {"all_햄버거 = 햄버거_사기(길이({recipient}))", "햄버거_전달하기(all_햄버거, {recipient})"},
         {},
         {{"recipient", {"에게"}}, {"object", {"을", "를"}}}, {}, false},
        {"compute_average", "구하다", "평균", "call", "평균({source})", {}, {},
         {{"source", {"의"}}, {"object", {"을", "를"}}}, {}, false},
        {"compute_sum", "구하다", "합", "call", "합계({source})", {}, {},
         {{"source", {"의"}}, {"object", {"을", "를"}}}, {}, false},
        {"sort_collection", "정렬하다", "*", "call", "{patient}{patient_eul} 정렬한다", {},
         {"patient"},
         {{"agent", {"이", "가"}}, {"patient", {"을", "를"}}},
         {{"agent", "Person"}, {"patient", "Collection"}}, false},
        {"divide_values", "나누다", "*", "call", "나누기({dividend}, {divisor})", {},
         {"dividend", "divisor"},
         {{"dividend", {"을", "를"}}, {"divisor", {"로", "으로"}}}, {}, false},
        {"add_values", "더하다", "*", "call", "더하기({base}, {delta})", {},
         {"base", "delta"},
         {{"base", {"에", "와", "과"}}, {"delta", {"을", "를"}}}, {}, false},
        {"append_item", "넣다", "*", "call", "{target}에 덧붙인다({item})", {},
         {"item", "target"},
         {{"item", {"을", "를"}}, {"target", {"에"}}}, {}, false},
        {"read_from_file", "읽다", "*", "call", "줄별_읽기({source})", {},
         {"source"},
         {{"source", {"에서"}}, {"target", {"을", "를"}}},
         {{"source", "File"}}, false},
        {"save_value", "저장하다", "*", "call", "파일_쓰기({dest_or_default}, {content})", {},
         {"content"},
         {{"content", {"을", "를"}}, {"dest", {"에"}}}, {}, true},
        {"delete_file", "삭제하다", "*", "call", "파일_삭제({target})", {},
         {"target"},
         {{"target", {"을", "를"}}}, {}, true},
        {"print_value", "출력하다", "*", "call", "출력({value})", {},
         {"value"},
         {{"value", {"을", "를"}}}, {}, false},
        {"return_value", "돌려주다", "*", "return", "", {},
         {"value"},
         {{"value", {"을", "를"}}}, {}, false},
        {"verify_target", "검증하다", "*", "call", "검증({target})", {},
         {"target"},
         {{"target", {"을", "를"}}}, {}, false},
        {"log_event", "기록하다", "*", "call", "로그_기록({message})", {},
         {"message"},
         {{"message", {"을", "를"}}, {"dest", {"에"}}}, {}, false},
        {"notify_target", "알리다", "*", "call", "알림_전송({recipient_or_default}, {message})", {},
         {"message"},
         {{"recipient", {"에게"}}, {"message", {"을", "를"}}}, {}, false},
        {"convert_type", "변환하다", "*", "call", "{value}{value_eul} {target_type}{target_type_ro} 변환한다", {},
         {"value", "target_type"},
         {{"value", {"을", "를"}}, {"target_type", {"로", "으로"}}}, {}, false},
        {"halt_workflow", "중단하다", "*", "call", "중단", {},
         {},
         {{"target", {"을", "를"}}}, {}, true},
        {"push_person", "밀다", "*", "call", "밀기({agent}, {patient})", {},
         {"agent", "patient"},
         {{"agent", {"이", "가"}}, {"patient", {"을", "를"}}},
         {{"agent", "Person"}, {"patient", "Person"}}, false},
        {"empty_predicate", "비다", "*", "call", "길이({subject}) == 0", {},
         {"subject"},
         {{"subject", {"이", "가", "은", "는"}}}, {}, false},
        {"qualitative_judge", "판단하다", "*", "qualitative_effect", "", {},
         {},
         {{"subject", {"을", "를", "이", "가"}}}, {}, false},
    };

    return schema;
}

void DomainSchema::registerFrame(CompoundFrame frame)
{
    frames_.erase(
        std::remove_if(
            frames_.begin(),
            frames_.end(),
            [&frame](const CompoundFrame& existing) { return existing.id == frame.id; }),
        frames_.end());
    frames_.insert(frames_.begin(), std::move(frame));
}

void DomainSchema::registerEntity(std::string name, EntityDef def)
{
    entities_[std::move(name)] = std::move(def);
}

std::set<std::string> DomainSchema::registeredVerbs() const
{
    std::set<std::string> verbs;
    for (const auto& frame : frames_)
    {
        if (!frame.verb.empty())
        {
            verbs.insert(frame.verb);
        }
    }
    return verbs;
}

bool DomainSchema::isPrivilegedVerb(const std::string& verb) const
{
    for (const auto& frame : frames_)
    {
        if (frame.verb == verb && frame.privileged)
        {
            return true;
        }
    }
    return isCorePrivilegedVerb(verb);
}

std::optional<std::string> DomainSchema::resolveUnitAttr(const std::string& unit) const
{
    const auto it = unitToAttr_.find(unit);
    if (it == unitToAttr_.end())
    {
        return std::nullopt;
    }
    return it->second;
}

std::optional<std::string> DomainSchema::resolveSchemaPath(
    const std::string& agent,
    const std::string& domain,
    const std::string& attr) const
{
    const EntityDef* agentEnt = findEntity(agent);
    const EntityDef* domainEnt = findEntity(domain);
    if (agentEnt == nullptr || domainEnt == nullptr)
    {
        return std::nullopt;
    }

    const bool hasDomain =
        std::find(agentEnt->attrs.begin(), agentEnt->attrs.end(), domain) != agentEnt->attrs.end();
    const bool hasAttr =
        std::find(domainEnt->attrs.begin(), domainEnt->attrs.end(), attr) != domainEnt->attrs.end();
    if (hasDomain && hasAttr)
    {
        return agent + "_" + domain + "_" + attr;
    }
    return std::nullopt;
}

std::optional<std::vector<std::string>> DomainSchema::findAmbiguousAttr(const std::string& attr) const
{
    const auto it = ambiguousAttrs_.find(attr);
    if (it == ambiguousAttrs_.end())
    {
        return std::nullopt;
    }
    return it->second;
}

const EntityDef* DomainSchema::findEntity(const std::string& name) const
{
    const auto it = entities_.find(name);
    if (it == entities_.end())
    {
        return nullptr;
    }
    return &it->second;
}

const CompoundFrame* DomainSchema::findMatchingFrame(
    const std::string& verb,
    const std::vector<std::string>& objectHeads) const
{
    return findMatchingFrame(verb, objectHeads, {});
}

const CompoundFrame* DomainSchema::findMatchingFrame(
    const std::string& verb,
    const std::vector<std::string>& objectHeads,
    const std::vector<std::string>& particles) const
{
    auto coversParticles = [&particles](const CompoundFrame& frame) -> bool {
        if (particles.empty())
        {
            return true;
        }
        for (const auto& p : particles)
        {
            if (p.empty() || p == "은" || p == "는")
            {
                continue;
            }
            bool accepted = false;
            for (const auto& [slotName, allowed] : frame.slots)
            {
                (void)slotName;
                if (std::find(allowed.begin(), allowed.end(), p) != allowed.end())
                {
                    accepted = true;
                    break;
                }
            }
            if (!accepted)
            {
                return false;
            }
        }
        return true;
    };

    for (const auto& frame : frames_)
    {
        if (frame.verb == verb && frame.objectHead != "*" &&
            std::find(objectHeads.begin(), objectHeads.end(), frame.objectHead) != objectHeads.end() &&
            coversParticles(frame))
        {
            return &frame;
        }
    }
    for (const auto& frame : frames_)
    {
        if (frame.verb == verb && frame.objectHead != "*" &&
            std::find(objectHeads.begin(), objectHeads.end(), frame.objectHead) != objectHeads.end())
        {
            return &frame;
        }
    }
    for (const auto& frame : frames_)
    {
        if (frame.verb == verb && frame.objectHead == "*" && coversParticles(frame))
        {
            return &frame;
        }
    }
    for (const auto& frame : frames_)
    {
        if (frame.verb == verb && frame.objectHead == "*")
        {
            return &frame;
        }
    }
    return nullptr;
}

} // namespace korean_ir
} // namespace kingsejong
