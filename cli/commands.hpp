#pragma once

#include "toml_mini.hpp"

#include <filesystem>
#include <string>

namespace macroduck::cli {

struct InitOptions {
	std::string name;
	std::filesystem::path dir;
	std::string description = "SQL macro extension for DuckDB";
	std::string repo_github = "your-org-or-github-handle/your-extension";
	std::string license = "MIT";
	std::string maintainer = "your-github-handle";
	bool dedicated_schema = false;
	bool vendor = true;
	std::string excluded_platforms {kDefaultExcludedPlatforms};
	std::string opt_in_platforms;
	std::string macroduck_repo = "lexvicacom/macroduck";
	std::string macroduck_ref = "main";
	std::string macroduck_sha256;
	bool with_description = false;
};

struct CheckOptions {
	std::filesystem::path dir = ".";
	std::string duckdb_bin = "duckdb";
	bool run_duckdb = true;
	std::filesystem::path github_output_path;
};

struct TestOptions {
	std::filesystem::path dir = ".";
	std::string duckdb_bin = "duckdb";
	std::filesystem::path extension_path;
};

struct DescriptionOptions {
	std::filesystem::path dir = ".";
	std::filesystem::path out_path;
	std::string ref_override;
	std::string version_override;
	bool with_comments = false;
};

struct VendorOptions {
	std::filesystem::path dir = ".";
};

bool is_valid_extension_name(const std::string &name);
bool validate_macro_sql_text(const std::string &sql, std::string &error);
std::string render_description_yml(const DescriptionOptions &options, std::string &error);

int cmd_init(const InitOptions &options);
int cmd_vendor(const VendorOptions &options);
int cmd_check(const CheckOptions &options);
int cmd_test(const TestOptions &options);
int cmd_description(const DescriptionOptions &options);

} // namespace macroduck::cli
