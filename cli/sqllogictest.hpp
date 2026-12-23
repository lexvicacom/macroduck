#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace macroduck::cli {

enum class SltKind {
	Require,
	StatementOk,
	StatementError,
	Query,
};

enum class SortMode {
	NoSort,
	RowSort,
	ValueSort,
};

struct SltRecord {
	SltKind kind = SltKind::StatementOk;
	std::size_t line = 0;
	std::string require_ext;
	std::string col_types;
	SortMode sort_mode = SortMode::NoSort;
	std::string sql;
	std::vector<std::string> expected;
};

struct SltParseResult {
	bool ok = false;
	std::string error;
	std::vector<SltRecord> records;
};

struct SltRunOptions {
	std::string duckdb_bin = "duckdb";
	std::string extension_name;
	std::filesystem::path extension_path;
	std::vector<std::filesystem::path> sql_files;
	bool dedicated_schema = false;
};

struct SltFailure {
	std::size_t line = 0;
	std::string message;
};

struct SltFileResult {
	std::filesystem::path path;
	std::size_t passed = 0;
	std::size_t skipped = 0;
	std::vector<SltFailure> failures;
};

SltParseResult parse_sqllogictest(const std::string &content, const std::string &source_name = "<memory>");
SltFileResult run_sqllogictest_file(const std::filesystem::path &test_file, const SltRunOptions &options);

} // namespace macroduck::cli
