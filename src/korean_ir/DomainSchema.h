#pragma once

/**
 * @file DomainSchema.h
 * @brief Domain entity ontology, unit-to-attribute mappings, and compound case-frame registry.
 * @author KingSejong Team
 * @date 2026-12-07
 */

#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace kingsejong {
namespace korean_ir {

/**
 * @struct EntityDef
 * @brief Schema definition for a named domain entity.
 */
struct EntityDef
{
    std::string type;                ///< Semantic type name (e.g., "Person", "Exam", "File", "Collection").
    std::string element;             ///< Optional singular element entity name for collections.
    std::vector<std::string> attrs;  ///< Valid attribute names accessible on this entity.
};

/**
 * @struct CompoundFrame
 * @brief Predicate-argument case frame keyed by verb lemma and optional compound object head.
 */
struct CompoundFrame
{
    std::string id;                                                            ///< Unique frame identifier.
    std::string verb;                                                          ///< Verb dictionary lemma (e.g., "구하다").
    std::string objectHead = "*";                                              ///< Compound object head or "*" wildcard.
    std::string kind = "call";                                                 ///< Frame kind: "call", "workflow_protocol", "return", etc.
    std::string callTemplate;                                                  ///< KSJ call template with `{slot}` placeholders.
    std::vector<std::string> steps;                                            ///< Multi-step KSJ templates for workflow protocols.
    std::vector<std::string> requiredSlots;                                    ///< Mandatory slot names required before lowering.
    std::vector<std::pair<std::string, std::vector<std::string>>> slots;       ///< Ordered (slotName, allowedParticles) pairs.
    std::map<std::string, std::string> slotTypes;                              ///< Optional semantic type constraint per slot name.
    bool privileged = false;                                                   ///< True if this action requires sandbox privileges and must never be auto-corrected.
};

/**
 * @class DomainSchema
 * @brief Loads, mutates, and queries domain entities, units, ambiguous attributes, and compound predicate frames.
 */
class DomainSchema
{
public:
    /**
     * @brief Construct an empty domain schema.
     */
    DomainSchema() = default;

    /**
     * @brief Load a DomainSchema from a UTF-8 JSON file on disk.
     * @param path Path to the JSON schema file.
     * @return Populated DomainSchema instance.
     * @throws std::runtime_error If the file cannot be opened or contains invalid JSON.
     */
    static DomainSchema loadFromFile(const std::string& path);

    /**
     * @brief Parse a DomainSchema from an in-memory JSON object.
     * @param j Parsed nlohmann::json root object.
     * @return Populated DomainSchema instance.
     * @throws std::runtime_error If required schema fields are missing or malformed.
     */
    static DomainSchema loadFromJson(const nlohmann::json& j);

    /**
     * @brief Build a minimal built-in fallback schema usable without filesystem access (e.g., WASM or LSP).
     * @return Minimal DomainSchema containing core procedural frames and common entities.
     */
    static DomainSchema loadMinimalEmbedded();

    /**
     * @brief Register or replace a compound predicate frame dynamically (e.g., from a user procedure definition).
     * @param frame CompoundFrame to insert; prioritized ahead of existing frames with the same verb.
     */
    void registerFrame(CompoundFrame frame);

    /**
     * @brief Register or replace a domain entity definition dynamically.
     * @param name Entity identifier name.
     * @param def Entity definition metadata.
     */
    void registerEntity(std::string name, EntityDef def);

    /**
     * @brief Return all registered verb dictionary lemmas across all compound frames.
     * @return Sorted set of verb lemma strings.
     */
    std::set<std::string> registeredVerbs() const;

    /**
     * @brief Return all registered compound predicate frames in lookup priority order.
     * @return Const reference to the frame vector.
     */
    const std::vector<CompoundFrame>& frames() const { return frames_; }

    /**
     * @brief Return all registered domain entities keyed by name.
     * @return Const reference to the entity map.
     */
    const std::map<std::string, EntityDef>& entities() const { return entities_; }

    /**
     * @brief Check whether any frame for the given verb lemma is marked privileged (file/network/process mutation).
     * @param verb Verb dictionary lemma (e.g., "삭제하다").
     * @return true if the verb has privileged frames.
     */
    bool isPrivilegedVerb(const std::string& verb) const;

    /**
     * @brief Resolve a measurement unit (e.g., "점") to its canonical attribute name (e.g., "점수").
     * @param unit Korean unit noun.
     * @return Canonical attribute name if registered, otherwise std::nullopt.
     */
    std::optional<std::string> resolveUnitAttr(const std::string& unit) const;

    /**
     * @brief Resolve a unique flat schema variable path (`agent_domain_attr`) if valid in the entity graph.
     * @param agent Owner/agent entity name.
     * @param domain Domain attribute/entity name (e.g., "국어시험").
     * @param attr Target leaf attribute name (e.g., "점수").
     * @return Resolved flat path if valid, otherwise std::nullopt.
     */
    std::optional<std::string> resolveSchemaPath(
        const std::string& agent,
        const std::string& domain,
        const std::string& attr) const;

    /**
     * @brief Check whether an attribute name is registered as ambiguous.
     * @param attr Attribute name to check.
     * @return Candidate disambiguated attribute names if ambiguous, otherwise std::nullopt.
     */
    std::optional<std::vector<std::string>> findAmbiguousAttr(const std::string& attr) const;

    /**
     * @brief Return all registered ambiguous attribute mappings in deterministic key order.
     * @return Reference to the map of ambiguous attribute name to candidate list.
     */
    const std::map<std::string, std::vector<std::string>>& ambiguousAttrs() const { return ambiguousAttrs_; }

    /**
     * @brief Look up an entity definition by name.
     * @param name Entity name.
     * @return Pointer to EntityDef if present, otherwise nullptr.
     */
    const EntityDef* findEntity(const std::string& name) const;

    /**
     * @brief Find the most specific compound frame matching a verb lemma and candidate object heads.
     * @param verb Verb dictionary lemma.
     * @param objectHeads Object head nouns extracted from accusative NPs.
     * @return Pointer to matching CompoundFrame (exact objectHead preferred over "*"), or nullptr.
     */
    const CompoundFrame* findMatchingFrame(
        const std::string& verb,
        const std::vector<std::string>& objectHeads) const;

    /**
     * @brief Find the most specific compound frame matching verb, object heads, and present case particles.
     * @param verb Verb dictionary lemma.
     * @param objectHeads Object head nouns extracted from accusative NPs.
     * @param particles Explicit non-topic case particles present in the clause.
     * @return Pointer to best matching CompoundFrame, or nullptr.
     */
    const CompoundFrame* findMatchingFrame(
        const std::string& verb,
        const std::vector<std::string>& objectHeads,
        const std::vector<std::string>& particles) const;

private:
    std::map<std::string, EntityDef> entities_;                         ///< Registered domain entities keyed by name.
    std::map<std::string, std::string> unitToAttr_;                     ///< Unit noun to canonical attribute mapping.
    std::map<std::string, std::vector<std::string>> ambiguousAttrs_;    ///< Ambiguous attribute to disambiguation candidates.
    std::vector<CompoundFrame> frames_;                                 ///< Registered compound predicate frames in lookup order.
};

} // namespace korean_ir
} // namespace kingsejong
