#include "macroduck/runtime.hpp"

#include "duckdb/common/exception.hpp"
#include "duckdb/common/string_util.hpp"
#include "duckdb/common/types.hpp"
#include "duckdb/main/extension/extension_loader.hpp"
#include "duckdb/parser/parsed_data/create_macro_info.hpp"
#include "duckdb/parser/parser.hpp"
#include "duckdb/parser/statement/create_statement.hpp"

#include <algorithm>
#include <cctype>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#if __has_include("duckdb/common/identifier.hpp")
#define MACRODUCK_DUCKDB_V2 1
#else
#define MACRODUCK_DUCKDB_V2 0
#endif

namespace macroduck {
namespace {

std::string ToLowerAscii(std::string value) {
	std::transform(value.begin(), value.end(), value.begin(),
	               [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
	return value;
}

struct MacroKey {
	duckdb::CatalogType type;
	std::string schema;
	std::string name;

	bool operator==(const MacroKey &other) const {
		return type == other.type && schema == other.schema && name == other.name;
	}
};

struct MacroKeyHash {
	std::size_t operator()(const MacroKey &key) const noexcept {
		std::size_t seed = std::hash<int>{}(static_cast<int>(key.type));
		seed ^= std::hash<std::string>{}(key.schema) + 0x9e3779b9U + (seed << 6U) + (seed >> 2U);
		seed ^= std::hash<std::string>{}(key.name) + 0x9e3779b9U + (seed << 6U) + (seed >> 2U);
		return seed;
	}
};

} // namespace

void RegisterSqlMacros(duckdb::ExtensionLoader &loader,
                       const SqlChunk *chunks,
                       std::size_t chunk_count,
                       const RegisterOptions &options) {
	if (!options.description.empty()) {
		loader.SetDescription(options.description);
	}
#if MACRODUCK_DUCKDB_V2
	if (options.dedicated_schema) {
		loader.UseDedicatedSchemaForExtension();
	}
#else
	(void)options.dedicated_schema;
#endif

	std::vector<duckdb::unique_ptr<duckdb::CreateMacroInfo>> merged;
	std::unordered_map<MacroKey, std::size_t, MacroKeyHash> index_by_key;

	for (std::size_t i = 0; i < chunk_count; ++i) {
		const SqlChunk &chunk = chunks[i];
		const char *chunk_name = chunk.name ? chunk.name : "<embedded>";
		std::string sql;
		if (chunk.data && chunk.size > 0) {
			sql.assign(reinterpret_cast<const char *>(chunk.data), chunk.size);
		}

#if MACRODUCK_DUCKDB_V2
		auto parser = duckdb::Parser::GetBuiltinParser();
#else
		duckdb::Parser parser;
#endif
		try {
			parser.ParseQuery(sql);
		} catch (const std::exception &ex) {
			throw duckdb::InvalidInputException(
			    "macroduck: failed to parse SQL file '%s': %s", chunk_name, ex.what());
		}

		for (auto &stmt : parser.statements) {
			if (stmt->type != duckdb::StatementType::CREATE_STATEMENT) {
				throw duckdb::InvalidInputException(
				    "macroduck: only CREATE MACRO / CREATE TABLE MACRO statements are allowed (in '%s')",
				    chunk_name);
			}
			auto &create_stmt = stmt->Cast<duckdb::CreateStatement>();
			if (!create_stmt.info ||
			    (create_stmt.info->type != duckdb::CatalogType::MACRO_ENTRY &&
			     create_stmt.info->type != duckdb::CatalogType::TABLE_MACRO_ENTRY)) {
				throw duckdb::InvalidInputException(
				    "macroduck: only CREATE MACRO / CREATE TABLE MACRO statements are allowed (in '%s')",
				    chunk_name);
			}

			duckdb::unique_ptr<duckdb::CreateMacroInfo> info(
			    static_cast<duckdb::CreateMacroInfo *>(create_stmt.info.release()));

			std::string schema_str;
			std::string name_str;

#if MACRODUCK_DUCKDB_V2
			const auto &qname = info->GetQualifiedName();
			if (!qname.Catalog().empty()) {
				throw duckdb::InvalidInputException(
				    "macroduck: catalog-qualified macro names are not allowed ('%s' in '%s')",
				    qname.ToString(), chunk_name);
			}
			if (qname.Schema().empty()) {
				info->SetSchema(duckdb::Identifier::DefaultSchema());
			}
			schema_str = info->GetQualifiedName().Schema().GetIdentifierName();
			name_str = info->GetQualifiedName().Name().GetIdentifierName();

			// Default-bind typed parameters so overload resolution works without a ClientContext.
			for (auto &macro : info->macros) {
				for (auto &type : macro->types) {
					if (type.IsUnbound()) {
						type = duckdb::UnboundType::TryDefaultBind(type);
					}
				}
			}
#else
			if (!info->catalog.empty()) {
				throw duckdb::InvalidInputException(
				    "macroduck: catalog-qualified macro names are not allowed ('%s.%s' in '%s')",
				    info->catalog, info->name, chunk_name);
			}
			if (info->schema.empty()) {
				info->schema = DEFAULT_SCHEMA;
			}
			schema_str = info->schema;
			name_str = info->name;
#endif

			info->temporary = true;
			info->internal = true;

			MacroKey key {info->type, ToLowerAscii(schema_str), ToLowerAscii(name_str)};
			auto it = index_by_key.find(key);
			if (it == index_by_key.end()) {
				index_by_key.emplace(std::move(key), merged.size());
				merged.push_back(std::move(info));
			} else if (info->on_conflict == duckdb::OnCreateConflict::REPLACE_ON_CONFLICT) {
				merged[it->second]->macros = std::move(info->macros);
				merged[it->second]->on_conflict = info->on_conflict;
			} else {
				auto &target_macros = merged[it->second]->macros;
				for (auto &macro : info->macros) {
					target_macros.push_back(std::move(macro));
				}
			}
		}
	}

	for (auto &info : merged) {
		loader.RegisterFunction(*info);
	}
}

} // namespace macroduck
