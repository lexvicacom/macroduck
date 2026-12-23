#include "commands.hpp"
#include "macroduck_version.hpp"
#include "sqllogictest.hpp"
#include "toml_mini.hpp"

#include <cassert>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

using namespace macroduck::cli;

static void expect(bool cond, const char *msg) {
	if (!cond) {
		std::cerr << "TEST FAILED: " << msg << "\n";
		std::exit(1);
	}
}

static void test_manifest_parser() {
	const std::string sample = R"toml(
# sample manifest
[extension]
name = "cool_macros"
version = "1.2.3"
description = "Cool \"quoted\" macros"
license = "Apache-2.0"
maintainers = ["alice", "bob"]
sql_files = [
  "sql/a.sql",
  "sql/b.sql",
]
dedicated_schema = true

[repo]
github = "acme/cool-macros"
ref = "v1.2.3"

[docs]
hello_world = """
SELECT cool_macros_hi('x');
"""
extended_description = "Longer description"
)toml";

	const auto res = parse_manifest_string(sample, "sample.toml");
	expect(res.ok, res.error.c_str());
	expect(res.manifest.name == "cool_macros", "name mismatch");
	expect(res.manifest.version == "1.2.3", "version mismatch");
	expect(res.manifest.description == "Cool \"quoted\" macros", "description mismatch");
	expect(res.manifest.license == "Apache-2.0", "license mismatch");
	expect(res.manifest.maintainers.size() == 2 && res.manifest.maintainers[1] == "bob", "maintainers mismatch");
	expect(res.manifest.sql_files.size() == 2 && res.manifest.sql_files[0] == "sql/a.sql", "sql_files mismatch");
	expect(res.manifest.dedicated_schema, "dedicated_schema mismatch");
	expect(res.manifest.repo_github == "acme/cool-macros", "repo.github mismatch");
	expect(res.manifest.repo_ref == "v1.2.3", "repo.ref mismatch");
	expect(res.manifest.docs_hello_world == "SELECT cool_macros_hi('x');\n", "docs.hello_world mismatch");
	expect(res.manifest.docs_extended_description == "Longer description", "docs.extended_description mismatch");
}

static void test_extension_name_validation() {
	expect(is_valid_extension_name("sample_macros"), "valid name rejected");
	expect(is_valid_extension_name("a1"), "valid short name rejected");
	expect(!is_valid_extension_name(""), "empty name accepted");
	expect(!is_valid_extension_name("BadName"), "uppercase name accepted");
	expect(!is_valid_extension_name("1abc"), "leading digit accepted");
	expect(!is_valid_extension_name("a-b"), "hyphen accepted");
}

static void test_sqllogictest_parser() {
	const std::string sample = R"slt(
# comment
require sample_macros

statement ok
CREATE TABLE t AS SELECT 1 AS x;

query I rowsort
SELECT x FROM t;
----
1

statement error
SELECT nope();
----
Catalog Error

mode skip
statement ok
SELECT ignored();
mode unskip
)slt";

	const auto res = parse_sqllogictest(sample, "sample.test");
	expect(res.ok, res.error.c_str());
	expect(res.records.size() == 4, "expected 4 records (skip mode ignored 5th)");
	expect(res.records[0].kind == SltKind::Require && res.records[0].require_ext == "sample_macros", "require record");
	expect(res.records[1].kind == SltKind::StatementOk, "statement ok record");
	expect(res.records[2].kind == SltKind::Query && res.records[2].sort_mode == SortMode::RowSort, "query record");
	expect(res.records[2].expected.size() == 1 && res.records[2].expected[0] == "1", "query expected");
	expect(res.records[3].kind == SltKind::StatementError, "statement error record");
	expect(res.records[3].expected.size() == 1 && res.records[3].expected[0] == "Catalog Error", "error expected");
}

static std::string read_all(const std::filesystem::path &path) {
	std::ifstream in(path, std::ios::binary);
	std::ostringstream oss;
	oss << in.rdbuf();
	return oss.str();
}

static void test_description_and_init_options() {
	const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
	const auto base = std::filesystem::temp_directory_path() / ("macroduck_unit_" + std::to_string(now));
	const auto plain_dir = base / "plain_ext";
	const auto desc_dir = base / "desc_ext";
	const auto tag_dir = base / "tag_ext";

	InitOptions plain_opts;
	plain_opts.name = "plain_ext";
	plain_opts.dir = plain_dir;
	plain_opts.with_description = false;
	expect(cmd_init(plain_opts) == 0, "cmd_init without description failed");
	expect(!std::filesystem::exists(plain_dir / "description.yml"), "unexpected description.yml created");
	const std::string plain_cmake = read_all(plain_dir / "CMakeLists.txt");
	expect(plain_cmake.find("archive/main.tar.gz") != std::string::npos,
	       "default CMakeLists.txt should use archive/main.tar.gz");
	expect(plain_cmake.find("DOWNLOAD_EXTRACT_TIMESTAMP TRUE") != std::string::npos,
	       "default CMakeLists.txt missing DOWNLOAD_EXTRACT_TIMESTAMP TRUE");
	expect(plain_cmake.find("GIT_REPOSITORY") == std::string::npos,
	       "default CMakeLists.txt should not use GIT_REPOSITORY");

	InitOptions tag_opts;
	tag_opts.name = "tag_ext";
	tag_opts.dir = tag_dir;
	tag_opts.macroduck_ref = "v0.1.0";
	tag_opts.macroduck_sha256 = "deadbeef0123456789abcdef0123456789abcdef0123456789abcdef01234567";
	expect(cmd_init(tag_opts) == 0, "cmd_init with tag ref failed");
	const std::string tag_cmake = read_all(tag_dir / "CMakeLists.txt");
	expect(tag_cmake.find("releases/download/v0.1.0/macroduck-v0.1.0-src.tar.gz") != std::string::npos,
	       "tag CMakeLists.txt should use release source tarball URL");
	expect(tag_cmake.find("URL_HASH SHA256=deadbeef0123456789abcdef0123456789abcdef0123456789abcdef01234567") !=
	           std::string::npos,
	       "tag CMakeLists.txt missing URL_HASH SHA256");
	expect(tag_cmake.find("DOWNLOAD_EXTRACT_TIMESTAMP TRUE") != std::string::npos,
	       "tag CMakeLists.txt missing DOWNLOAD_EXTRACT_TIMESTAMP TRUE");
	expect(tag_cmake.find("GIT_REPOSITORY") == std::string::npos,
	       "tag CMakeLists.txt should not use GIT_REPOSITORY");

	InitOptions desc_opts;
	desc_opts.name = "desc_ext";
	desc_opts.dir = desc_dir;
	desc_opts.with_description = true;
	expect(cmd_init(desc_opts) == 0, "cmd_init with description failed");
	expect(std::filesystem::exists(desc_dir / "description.yml"), "description.yml was not created");

	const std::string scaffolded = read_all(desc_dir / "description.yml");
	expect(scaffolded.find("extensions/desc_ext/description.yml") != std::string::npos,
	       "scaffolded description.yml missing submission path comment");
	expect(scaffolded.find("# EDIT:") != std::string::npos,
	       "scaffolded description.yml missing EDIT hints");
	expect(scaffolded.find("extension:") != std::string::npos && scaffolded.find("repo:") != std::string::npos,
	       "scaffolded description.yml missing required YAML sections");

	std::string err;
	DescriptionOptions render_plain;
	render_plain.dir = desc_dir;
	render_plain.ref_override = "0123456789abcdef0123456789abcdef01234567";
	render_plain.version_override = "1.2.3";
	render_plain.with_comments = false;
	const std::string plain_yml = render_description_yml(render_plain, err);
	expect(err.empty(), err.c_str());
	expect(plain_yml.find("# EDIT:") == std::string::npos, "plain description.yml should not contain EDIT comments");
	expect(plain_yml.find("version: 1.2.3") != std::string::npos, "version override missing");
	expect(plain_yml.find("ref: 0123456789abcdef0123456789abcdef01234567") != std::string::npos, "ref override missing");

	DescriptionOptions render_commented = render_plain;
	render_commented.with_comments = true;
	const std::string commented_yml = render_description_yml(render_commented, err);
	expect(err.empty(), err.c_str());
	expect(commented_yml.find("# DuckDB Community Extensions descriptor") != std::string::npos,
	       "commented description.yml missing header");
	expect(commented_yml.find("ref: 0123456789abcdef0123456789abcdef01234567\n") != std::string::npos,
	       "commented description.yml should not warn about non-main ref");

	std::error_code ec;
	std::filesystem::remove_all(base, ec);
}

static void test_version_metadata() {
	const std::string ver = macroduck::kVersion;
	const std::string commit = macroduck::kGitCommit;
	expect(!ver.empty(), "version string must not be empty");
	expect(ver[0] != 'v', "version string must not start with 'v'");
	expect(ver.find(' ') == std::string::npos && ver.find('\t') == std::string::npos &&
	           ver.find('\n') == std::string::npos,
	       "version string must not contain whitespace");
	expect(ver.find("$Format:") == std::string::npos, "version string contains unsubstituted git format");
	expect(!commit.empty(), "git commit string must not be empty");
	expect(commit.find("$Format:") == std::string::npos, "git commit string contains unsubstituted git format");
}

int main() {
	test_version_metadata();
	test_manifest_parser();
	test_extension_name_validation();
	test_sqllogictest_parser();
	test_description_and_init_options();
	std::cout << "All CLI unit tests passed.\n";
	return 0;
}
