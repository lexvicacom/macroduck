#include "macroduck/runtime.hpp"

#include "duckdb/common/enums/on_create_conflict.hpp"
#include "duckdb/common/enums/on_entry_not_found.hpp"
#include "duckdb/common/exception.hpp"
#include "duckdb/common/identifier.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/common/types.hpp"
#include "duckdb/main/extension/extension_loader.hpp"
#include "duckdb/parser/parsed_data/alter_table_info.hpp"
#include "duckdb/parser/parsed_data/create_macro_info.hpp"
#include "duckdb/parser/parser.hpp"
#include "duckdb/parser/statement/alter_statement.hpp"
#include "duckdb/parser/statement/create_statement.hpp"

#include <unordered_map>
#include <utility>
#include <vector>

namespace macroduck {
namespace {

struct MacroKey {
	duckdb::CatalogType type;
	std::string schema;
	std::string name;

	bool operator==(const MacroKey &other) const {
		return type == other.type && schema == other.schema && name == other.name;
	}
};

struct MacroKeyHash {
	static void HashCombine(std::size_t &seed, std::size_t value) noexcept {
		constexpr std::size_t kGoldenRatio =
		    sizeof(std::size_t) >= 8 ? static_cast<std::size_t>(0x9e3779b97f4a7c15ULL)
		                             : static_cast<std::size_t>(0x9e3779b9U);
		seed ^= value + kGoldenRatio + (seed << 6U) + (seed >> 2U);
	}

	std::size_t operator()(const MacroKey &key) const noexcept {
		std::size_t seed = std::hash<int> {}(static_cast<int>(key.type));
		HashCombine(seed, std::hash<std::string> {}(key.schema));
		HashCombine(seed, std::hash<std::string> {}(key.name));
		return seed;
	}
};

struct PendingComment {
	MacroKey key;
	std::string name;
	std::string chunk_name;
	duckdb::Value value;
	duckdb::OnEntryNotFound if_not_found;
};

} // namespace

void RegisterSqlMacros(duckdb::ExtensionLoader &loader,
                       const SqlChunk *chunks,
                       std::size_t chunk_count,
                       const RegisterOptions &options) {
	if (chunk_count > 0 && chunks == nullptr) {
		throw duckdb::InvalidInputException("macroduck: SQL chunks pointer is null");
	}

	if (!options.description.empty()) {
		loader.SetDescription(options.description);
	}
	if (options.dedicated_schema) {
		loader.UseDedicatedSchemaForExtension();
	}

	const duckdb::Identifier default_schema =
	    options.dedicated_schema ? loader.GetRegisteredExtensionName() : duckdb::Identifier::DefaultSchema();
	const std::string default_schema_lower = duckdb::StringUtil::Lower(default_schema.GetIdentifierName());

	std::vector<duckdb::unique_ptr<duckdb::CreateMacroInfo>> merged;
	std::unordered_map<MacroKey, std::size_t, MacroKeyHash> index_by_key;
	std::vector<PendingComment> pending_comments;

	for (std::size_t i = 0; i < chunk_count; ++i) {
		const SqlChunk &chunk = chunks[i];
		const char *chunk_name = chunk.name ? chunk.name : "<embedded>";
		if (!chunk.data && chunk.size > 0) {
			throw duckdb::InvalidInputException(
			    "macroduck: SQL chunk '%s' has null data pointer with non-zero size", chunk_name);
		}
		std::string sql;
		if (chunk.data && chunk.size > 0) {
			sql.assign(reinterpret_cast<const char *>(chunk.data), chunk.size);
		}

		auto parser = duckdb::Parser::GetBuiltinParser();
		try {
			parser.ParseQuery(sql);
		} catch (const std::exception &ex) {
			throw duckdb::InvalidInputException("macroduck: failed to parse SQL file '%s': %s", chunk_name, ex.what());
		}

		for (auto &stmt : parser.statements) {
			if (stmt->type == duckdb::StatementType::ALTER_STATEMENT) {
				auto &alter_stmt = stmt->Cast<duckdb::AlterStatement>();
				if (!alter_stmt.info || alter_stmt.info->type != duckdb::AlterType::SET_COMMENT) {
					throw duckdb::InvalidInputException(
					    "macroduck: only CREATE MACRO / CREATE TABLE MACRO (and COMMENT ON MACRO) statements are allowed (in '%s')",
					    chunk_name);
				}
				auto &comment_info = alter_stmt.info->Cast<duckdb::SetCommentInfo>();
				if (comment_info.entry_catalog_type != duckdb::CatalogType::MACRO_ENTRY &&
				    comment_info.entry_catalog_type != duckdb::CatalogType::TABLE_MACRO_ENTRY) {
					throw duckdb::InvalidInputException(
					    "macroduck: only CREATE MACRO / CREATE TABLE MACRO (and COMMENT ON MACRO) statements are allowed (in '%s')",
					    chunk_name);
				}

				const auto &qname = comment_info.GetQualifiedName();
				if (!qname.Catalog().empty()) {
					throw duckdb::InvalidInputException(
					    "macroduck: catalog-qualified macro names are not allowed ('%s' in '%s')",
					    qname.ToString(),
					    chunk_name);
				}
				if (qname.Schema().empty()) {
					comment_info.SetQualifiedName(qname.Catalog(), default_schema, qname.Name());
				} else if (options.dedicated_schema &&
				           duckdb::StringUtil::Lower(qname.Schema().GetIdentifierName()) != default_schema_lower) {
					throw duckdb::InvalidInputException(
					    "macroduck: schema-qualified macro names outside dedicated schema '%s' are not allowed ('%s' in '%s')",
					    default_schema.GetIdentifierName(),
					    qname.ToString(),
					    chunk_name);
				}
				const std::string schema_str = comment_info.GetQualifiedName().Schema().GetIdentifierName();
				const std::string name_str = comment_info.GetQualifiedName().Name().GetIdentifierName();

				MacroKey key {comment_info.entry_catalog_type,
				              duckdb::StringUtil::Lower(schema_str),
				              duckdb::StringUtil::Lower(name_str)};
				pending_comments.push_back(PendingComment {
				    std::move(key),
				    name_str,
				    chunk_name,
				    comment_info.comment_value,
				    comment_info.if_not_found,
				});
				continue;
			}

			if (stmt->type != duckdb::StatementType::CREATE_STATEMENT) {
				throw duckdb::InvalidInputException(
				    "macroduck: only CREATE MACRO / CREATE TABLE MACRO (and COMMENT ON MACRO) statements are allowed (in '%s')",
				    chunk_name);
			}
			auto &create_stmt = stmt->Cast<duckdb::CreateStatement>();
			if (!create_stmt.info || (create_stmt.info->type != duckdb::CatalogType::MACRO_ENTRY &&
			                          create_stmt.info->type != duckdb::CatalogType::TABLE_MACRO_ENTRY)) {
				throw duckdb::InvalidInputException(
				    "macroduck: only CREATE MACRO / CREATE TABLE MACRO (and COMMENT ON MACRO) statements are allowed (in '%s')",
				    chunk_name);
			}

			auto *raw_macro_info = dynamic_cast<duckdb::CreateMacroInfo *>(create_stmt.info.get());
			if (!raw_macro_info) {
				throw duckdb::InvalidInputException(
				    "macroduck: unexpected macro create info type (in '%s')", chunk_name);
			}
			create_stmt.info.release();
			duckdb::unique_ptr<duckdb::CreateMacroInfo> info(raw_macro_info);

			const auto &qname = info->GetQualifiedName();
			if (!qname.Catalog().empty()) {
				throw duckdb::InvalidInputException(
				    "macroduck: catalog-qualified macro names are not allowed ('%s' in '%s')",
				    qname.ToString(),
				    chunk_name);
			}
			if (qname.Schema().empty()) {
				info->SetSchema(default_schema);
			} else if (options.dedicated_schema &&
			           duckdb::StringUtil::Lower(qname.Schema().GetIdentifierName()) != default_schema_lower) {
				throw duckdb::InvalidInputException(
				    "macroduck: schema-qualified macro names outside dedicated schema '%s' are not allowed ('%s' in '%s')",
				    default_schema.GetIdentifierName(),
				    qname.ToString(),
				    chunk_name);
			}
			const std::string schema_str = info->GetQualifiedName().Schema().GetIdentifierName();
			const std::string name_str = info->GetQualifiedName().Name().GetIdentifierName();

			// Default-bind typed parameters so overload resolution works without a ClientContext.
			for (auto &macro : info->macros) {
				for (auto &type : macro->types) {
					if (type.IsUnbound()) {
						type = duckdb::UnboundType::TryDefaultBind(type);
					}
				}
			}

			info->temporary = true;
			info->internal = true;

			MacroKey key {info->type, duckdb::StringUtil::Lower(schema_str), duckdb::StringUtil::Lower(name_str)};
			auto it = index_by_key.find(key);
			if (it == index_by_key.end()) {
				index_by_key.emplace(std::move(key), merged.size());
				merged.push_back(std::move(info));
			} else {
				switch (info->on_conflict) {
				case duckdb::OnCreateConflict::REPLACE_ON_CONFLICT:
					merged[it->second]->macros = std::move(info->macros);
					merged[it->second]->on_conflict = info->on_conflict;
					break;
				case duckdb::OnCreateConflict::IGNORE_ON_CONFLICT:
					break;
				case duckdb::OnCreateConflict::ALTER_ON_CONFLICT: {
					auto &target_macros = merged[it->second]->macros;
					for (auto &macro : info->macros) {
						target_macros.push_back(std::move(macro));
					}
					break;
				}
				case duckdb::OnCreateConflict::ERROR_ON_CONFLICT:
				default:
					throw duckdb::InvalidInputException(
					    "macroduck: duplicate macro definition '%s' (in '%s'); use comma-separated overloads or CREATE OR REPLACE MACRO",
					    name_str,
					    chunk_name);
				}
			}
		}
	}

	for (const auto &entry : pending_comments) {
		auto it = index_by_key.find(entry.key);
		if (it == index_by_key.end()) {
			if (entry.if_not_found == duckdb::OnEntryNotFound::THROW_EXCEPTION) {
				throw duckdb::InvalidInputException(
				    "macroduck: COMMENT ON MACRO references unknown macro '%s' (in '%s')",
				    entry.name,
				    entry.chunk_name);
			}
			continue;
		}
		merged[it->second]->comment = entry.value;
	}

	for (auto &info : merged) {
		if (info->on_conflict != duckdb::OnCreateConflict::IGNORE_ON_CONFLICT) {
			info->on_conflict = duckdb::OnCreateConflict::ERROR_ON_CONFLICT;
		}
		loader.RegisterFunction(*info);
	}
}

} // namespace macroduck
