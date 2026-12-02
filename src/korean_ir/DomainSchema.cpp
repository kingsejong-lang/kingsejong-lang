/**
 * @file DomainSchema.cpp
 * @brief Implementation of domain ontology, unit mapping, and compound case-frame registry.
 * @author KingSejong Team
 * @date 2026-12-02
 */

#include "korean_ir/DomainSchema.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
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
