#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace macroduck::cli {

struct Manifest {
	std::string name;
	std::string version = "0.1.0";
	std::string description;
	std::string license = "MIT";
	std::vector<std::string> maintainers;
	std::vector<std::string> sql_files;
	bool dedicated_schema = false;
	std::string excluded_platforms;

	std::string repo_github;
	std::string repo_ref = "main";

	std::string docs_hello_world;
	std::string docs_extended_description;
};

struct ParseResult {
	bool ok = false;
	std::string error;
	Manifest manifest;
};

std::string quote_toml_string(std::string_view s);
ParseResult parse_manifest_string(const std::string &content, const std::string &source_name = "<memory>");
ParseResult load_manifest_file(const std::filesystem::path &path);

} // namespace macroduck::cli
