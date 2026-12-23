#include "commands.hpp"

#include "process.hpp"
#include "sqllogictest.hpp"
#include "toml_mini.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <vector>

namespace macroduck::cli {
namespace {

namespace fs = std::filesystem;

std::string read_text(const fs::path &path) {
	std::ifstream in(path, std::ios::binary);
	std::ostringstream oss;
	oss << in.rdbuf();
	return oss.str();
}

bool write_text(const fs::path &path, const std::string &content, std::string &err) {
	std::error_code ec;
	if (path.has_parent_path()) {
		fs::create_directories(path.parent_path(), ec);
		if (ec) {
			err = "failed to create directory " + path.parent_path().string() + ": " + ec.message();
			return false;
		}
	}
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	if (!out) {
		err = "failed to write file " + path.string();
		return false;
	}
	out << content;
	return true;
}

std::string yaml_quote(const std::string &s) {
	std::string out = "\"";
	for (const char ch : s) {
		if (ch == '\\' || ch == '"') {
			out.push_back('\\');
		}
		out.push_back(ch);
	}
	out.push_back('"');
	return out;
}

std::string to_lower(std::string s) {
	std::transform(s.begin(), s.end(), s.begin(),
	               [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
	return s;
}

// Strip SQL line/block comments and string literals to inspect statement keywords safely.
std::vector<std::string> split_sql_statement_prefixes(const std::string &sql) {
	std::vector<std::string> statements;
	std::string current;
	const std::size_t n = sql.size();
	std::size_t i = 0;

	while (i < n) {
		const char ch = sql[i];
		// Line comment: -- ... \n
		if (ch == '-' && i + 1 < n && sql[i + 1] == '-') {
			i += 2;
			while (i < n && sql[i] != '\n') {
				++i;
			}
			current.push_back(' ');
			continue;
		}
		// Block comment: /* ... */
		if (ch == '/' && i + 1 < n && sql[i + 1] == '*') {
			i += 2;
			while (i + 1 < n && !(sql[i] == '*' && sql[i + 1] == '/')) {
				++i;
			}
			i = (i + 1 < n) ? i + 2 : n;
			current.push_back(' ');
			continue;
		}
		// Single-quoted string literal
		if (ch == '\'') {
			++i;
			while (i < n) {
				if (sql[i] == '\'' && i + 1 < n && sql[i + 1] == '\'') {
					i += 2;
					continue;
				}
				if (sql[i] == '\'') {
					++i;
					break;
				}
				++i;
			}
			current += " '' ";
			continue;
		}
		// Double-quoted identifier
		if (ch == '"') {
			++i;
			while (i < n) {
				if (sql[i] == '"' && i + 1 < n && sql[i + 1] == '"') {
					i += 2;
					continue;
				}
				if (sql[i] == '"') {
					++i;
					break;
				}
				++i;
			}
			current += " \"\" ";
			continue;
		}
		if (ch == ';') {
			statements.push_back(std::move(current));
			current.clear();
			++i;
			continue;
		}
		current.push_back(ch);
		++i;
	}
	if (!current.empty()) {
		statements.push_back(std::move(current));
	}
	return statements;
}

bool is_create_macro_statement(const std::string &stmt) {
	std::istringstream iss(stmt);
	std::vector<std::string> toks;
	std::string tok;
	while (iss >> tok && toks.size() < 8) {
		toks.push_back(to_lower(tok));
	}
	if (toks.empty()) {
		return true; // whitespace/comment only
	}
	if (toks[0] != "create") {
		return false;
	}
	std::size_t idx = 1;
	if (idx + 1 < toks.size() && toks[idx] == "or" && toks[idx + 1] == "replace") {
		idx += 2;
	}
	if (idx < toks.size() && (toks[idx] == "temp" || toks[idx] == "temporary")) {
		++idx;
	}
	if (idx < toks.size() && toks[idx] == "table") {
		++idx;
	}
	return idx < toks.size() && (toks[idx] == "macro" || toks[idx] == "function");
}

std::vector<fs::path> resolve_sql_files(const fs::path &dir, const Manifest &manifest) {
	std::vector<fs::path> files;
	if (!manifest.sql_files.empty()) {
		for (const auto &rel : manifest.sql_files) {
			files.push_back(dir / rel);
		}
	} else {
		const fs::path sql_dir = dir / "sql";
		if (fs::is_directory(sql_dir)) {
			for (const auto &entry : fs::directory_iterator(sql_dir)) {
				if (entry.is_regular_file() && entry.path().extension() == ".sql") {
					files.push_back(entry.path());
				}
			}
		}
	}
	std::sort(files.begin(), files.end());
	return files;
}

bool load_project_manifest(const fs::path &dir, Manifest &out, std::string &error) {
	const fs::path manifest_path = dir / "macroduck.toml";
	if (!fs::exists(manifest_path)) {
		error = "missing macroduck.toml in " + dir.string();
		return false;
	}
	const auto parsed = load_manifest_file(manifest_path);
	if (!parsed.ok) {
		error = parsed.error;
		return false;
	}
	out = parsed.manifest;
	return true;
}

std::string build_cmake_sql_list(const std::vector<std::string> &files) {
	std::ostringstream oss;
	for (const auto &f : files) {
		oss << "    " << f << "\n";
	}
	return oss.str();
}

} // namespace

bool is_valid_extension_name(const std::string &name) {
	if (name.empty()) {
		return false;
	}
	if (!(name[0] >= 'a' && name[0] <= 'z')) {
		return false;
	}
	for (const char ch : name) {
		const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_';
		if (!ok) {
			return false;
		}
	}
	return true;
}

int cmd_init(const InitOptions &options) {
	if (!is_valid_extension_name(options.name)) {
		std::cerr << "error: extension name '" << options.name << "' must match ^[a-z][a-z0-9_]*$\n";
		return 1;
	}
	const fs::path target_dir = options.dir.empty() ? fs::path(options.name) : options.dir;
	if (fs::exists(target_dir)) {
		if (!fs::is_directory(target_dir) || !fs::is_empty(target_dir)) {
			std::cerr << "error: target directory already exists and is not empty: " << target_dir << "\n";
			return 1;
		}
	}

	std::string err;
	const std::vector<std::string> sql_files = {"sql/macros.sql"};

	{
		std::ostringstream toml;
		toml << "[extension]\n";
		toml << "name = \"" << options.name << "\"\n";
		toml << "version = \"0.1.0\"\n";
		toml << "description = \"" << options.description << "\"\n";
		toml << "license = \"" << options.license << "\"\n";
		toml << "maintainers = [\"" << options.maintainer << "\"]\n";
		toml << "sql_files = [\"sql/macros.sql\"]\n";
		toml << "dedicated_schema = " << (options.dedicated_schema ? "true" : "false") << "\n\n";
		toml << "[repo]\n";
		toml << "github = \"" << options.repo_github << "\"\n";
		toml << "ref = \"main\"\n\n";
		toml << "[docs]\n";
		toml << "hello_world = \"\"\"\n";
		toml << "SELECT " << options.name << "_hello('world');\n";
		toml << "\"\"\"\n";
		toml << "extended_description = \"" << options.description << "\"\n";
		if (!write_text(target_dir / "macroduck.toml", toml.str(), err)) {
			std::cerr << "error: " << err << "\n";
			return 1;
		}
	}

	{
		std::ostringstream cmake;
		cmake << "cmake_minimum_required(VERSION 3.20)\n\n";
		cmake << "if(DEFINED MACRODUCK_SOURCE_DIR AND EXISTS \"${MACRODUCK_SOURCE_DIR}/cmake/macroduck.cmake\")\n";
		cmake << "    include(\"${MACRODUCK_SOURCE_DIR}/cmake/macroduck.cmake\")\n";
		cmake << "else()\n";
		cmake << "    include(FetchContent)\n";
		cmake << "    FetchContent_Declare(\n";
		cmake << "        macroduck\n";
		const bool is_tag = !options.macroduck_ref.empty() && options.macroduck_ref[0] == 'v';
		if (is_tag) {
			cmake << "        URL https://github.com/" << options.macroduck_repo << "/releases/download/"
			      << options.macroduck_ref << "/macroduck-" << options.macroduck_ref << "-src.tar.gz\n";
		} else {
			cmake << "        URL https://github.com/" << options.macroduck_repo << "/archive/"
			      << options.macroduck_ref << ".tar.gz\n";
		}
		if (!options.macroduck_sha256.empty()) {
			cmake << "        URL_HASH SHA256=" << options.macroduck_sha256 << "\n";
		} else if (is_tag) {
			cmake << "        # URL_HASH SHA256=<paste from release SHA256SUMS.txt>\n";
		}
		cmake << "        DOWNLOAD_EXTRACT_TIMESTAMP TRUE\n";
		cmake << "    )\n";
		cmake << "    FetchContent_MakeAvailable(macroduck)\n";
		cmake << "endif()\n\n";
		cmake << "macroduck_sql_extension(\n";
		cmake << "    NAME " << options.name << "\n";
		cmake << "    VERSION \"0.1.0\"\n";
		cmake << "    DESCRIPTION \"" << options.description << "\"\n";
		if (options.dedicated_schema) {
			cmake << "    DEDICATED_SCHEMA\n";
		}
		cmake << "    SQL_FILES\n";
		cmake << build_cmake_sql_list(sql_files);
		cmake << ")\n";
		if (!write_text(target_dir / "CMakeLists.txt", cmake.str(), err)) {
			std::cerr << "error: " << err << "\n";
			return 1;
		}
	}

	{
		std::ostringstream mk;
		mk << "PROJ_DIR := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))\n";
		mk << "EXT_NAME=" << options.name << "\n";
		mk << "EXT_CONFIG=$(PROJ_DIR)extension_config.cmake\n\n";
		mk << "CI_TOOLS_DIR ?= $(PROJ_DIR)extension-ci-tools\n";
		mk << "include $(CI_TOOLS_DIR)/makefiles/duckdb_extension.Makefile\n";
		if (!write_text(target_dir / "Makefile", mk.str(), err)) {
			std::cerr << "error: " << err << "\n";
			return 1;
		}
	}

	{
		std::ostringstream cfg;
		cfg << "duckdb_extension_load(" << options.name << "\n";
		cfg << "    SOURCE_DIR ${CMAKE_CURRENT_LIST_DIR}\n";
		cfg << "    LOAD_TESTS\n";
		cfg << ")\n";
		if (!write_text(target_dir / "extension_config.cmake", cfg.str(), err)) {
			std::cerr << "error: " << err << "\n";
			return 1;
		}
	}

	{
		std::ostringstream sql;
		sql << "-- Define your DuckDB SQL macros here.\n";
		sql << "-- Only CREATE MACRO and CREATE TABLE MACRO statements are allowed.\n\n";
		sql << "CREATE MACRO " << options.name << "_hello(name) AS 'Hello, ' || name || '!';\n";
		if (!write_text(target_dir / "sql/macros.sql", sql.str(), err)) {
			std::cerr << "error: " << err << "\n";
			return 1;
		}
	}

	{
		std::ostringstream test;
		test << "# name: test/sql/" << options.name << ".test\n";
		test << "# group: [" << options.name << "]\n\n";
		test << "require " << options.name << "\n\n";
		test << "query I\n";
		test << "SELECT " << options.name << "_hello('DuckDB');\n";
		test << "----\n";
		test << "Hello, DuckDB!\n";
		if (!write_text(target_dir / "test/sql" / (options.name + ".test"), test.str(), err)) {
			std::cerr << "error: " << err << "\n";
			return 1;
		}
	}

	{
		std::ostringstream wf;
		wf << "name: ci\n\n";
		wf << "on:\n";
		wf << "  push:\n";
		wf << "    branches: [main]\n";
		wf << "    tags: ['v*']\n";
		wf << "  pull_request:\n\n";
		wf << "jobs:\n";
		wf << "  extension:\n";
		wf << "    uses: " << options.macroduck_repo << "/.github/workflows/sql_extension.yml@"
		   << options.macroduck_ref << "\n";
		wf << "    with:\n";
		wf << "      extension_name: " << options.name << "\n";
		wf << "      macroduck_ref: " << options.macroduck_ref << "\n";
		wf << "      run_native_build: ${{ github.ref_type == 'tag' }}\n";
		wf << "      # publish_release: true       # Attach binaries to GitHub Release (requires permissions: contents: write)\n";
		wf << "      # generate_description: true  # Emit commented description.yml artifact for community-extensions\n";
		wf << R"CI(
  # To self-sign releases, leave publish_release disabled and uncomment this job.
  # Adapt scripts/package_release.py for your extension name and build platforms:
  # https://github.com/AlexJReid/duckdb-x12-scanner/blob/5956a67df1dc290bf487a401fdf80fc1c45e47f5/scripts/package_release.py
  # Store the private key in the DUCKDB_EXTENSION_SIGNING_PK Actions secret.
  # signed_release:
  #   if: github.event_name == 'push' && github.ref_type == 'tag'
  #   needs: extension
  #   runs-on: ubuntu-24.04
  #   permissions:
  #     contents: write
  #   steps:
  #     - uses: actions/checkout@v4
  #       with:
  #         persist-credentials: false
  #     - uses: actions/download-artifact@v4
  #       with:
)CI";
		wf << "  #         pattern: " << options.name << "-*-extension-*\n";
		wf << R"CI(  #         path: artifacts
  #     - name: Sign and package extension binaries
  #       env:
  #         DUCKDB_EXTENSION_SIGNING_PK: ${{ secrets.DUCKDB_EXTENSION_SIGNING_PK }}
  #       run: |
  #         # Match the DuckDB version and platforms used by the extension job.
  #         python3 scripts/package_release.py 2.0.1 linux_amd64 linux_arm64 osx_arm64 windows_amd64
  #         tar -czf release/extension-repository.tar.gz -C release/repository .
  #     - name: Publish signed assets
  #       env:
  #         GH_TOKEN: ${{ github.token }}
  #         TAG: ${{ github.ref_name }}
  #       run: |
  #         assets=(release/*.duckdb_extension release/extension-repository.tar.gz)
  #         if gh release view -- "$TAG" >/dev/null; then
  #           gh release upload --clobber -- "$TAG" "${assets[@]}"
  #         else
  #           gh release create --verify-tag --generate-notes -- "$TAG" "${assets[@]}"
  #         fi
)CI";
		if (!write_text(target_dir / ".github/workflows/ci.yml", wf.str(), err)) {
			std::cerr << "error: " << err << "\n";
			return 1;
		}
	}

	{
		const std::string gi = "build/\nduckdb/\nextension-ci-tools/\n*.duckdb\n*.duckdb.wal\n";
		if (!write_text(target_dir / ".gitignore", gi, err)) {
			std::cerr << "error: " << err << "\n";
			return 1;
		}
	}

	{
		std::ostringstream readme;
		readme << "# " << options.name << "\n\n";
		readme << options.description << "\n\n";
		readme << "## Development\n\n";
		readme << "See the [MacroDuck repository](https://github.com/lexvicacom/macroduck) "
		          "for installation and usage instructions.\n\n";
		readme << "```bash\n";
		readme << "macroduck check .\n";
		readme << "macroduck test .\n";
		readme << "```\n\n";
		readme << "To generate `description.yml`, run this from the root of your extension fork.\n\n";
		readme << "```bash\n";
		readme << "macroduck description . > description.yml\n";
		readme << "```\n";
		if (!write_text(target_dir / "README.md", readme.str(), err)) {
			std::cerr << "error: " << err << "\n";
			return 1;
		}
	}

	if (options.with_description) {
		DescriptionOptions desc_opts;
		desc_opts.dir = target_dir;
		desc_opts.with_comments = true;
		const std::string yml = render_description_yml(desc_opts, err);
		if (!err.empty()) {
			std::cerr << "error: failed to generate description.yml: " << err << "\n";
			return 1;
		}
		if (!write_text(target_dir / "description.yml", yml, err)) {
			std::cerr << "error: " << err << "\n";
			return 1;
		}
	}

	std::cout << "Created macroduck SQL extension '" << options.name << "' in " << target_dir.string() << "\n";
	if (options.with_description) {
		std::cout << "Generated " << (target_dir / "description.yml").string()
		          << " (review '# EDIT:' comments before submitting to duckdb/community-extensions)\n";
	}
	return 0;
}

int cmd_check(const CheckOptions &options) {
	Manifest manifest;
	std::string err;
	if (!load_project_manifest(options.dir, manifest, err)) {
		std::cerr << "error: " << err << "\n";
		return 1;
	}
	if (!is_valid_extension_name(manifest.name)) {
		std::cerr << "error: invalid extension name '" << manifest.name << "' in macroduck.toml\n";
		return 1;
	}

	const std::vector<std::string> required_files = {"CMakeLists.txt", "Makefile", "extension_config.cmake"};
	for (const auto &rel : required_files) {
		if (!fs::exists(options.dir / rel)) {
			std::cerr << "error: missing required file: " << (options.dir / rel).string() << "\n";
			return 1;
		}
	}

	const auto sql_files = resolve_sql_files(options.dir, manifest);
	if (sql_files.empty()) {
		std::cerr << "error: no SQL files found\n";
		return 1;
	}

	std::ostringstream combined;
	for (const auto &sql_file : sql_files) {
		if (!fs::exists(sql_file)) {
			std::cerr << "error: SQL file does not exist: " << sql_file.string() << "\n";
			return 1;
		}
		const std::string content = read_text(sql_file);
		const auto stmts = split_sql_statement_prefixes(content);
		for (const auto &stmt : stmts) {
			if (!is_create_macro_statement(stmt)) {
				std::cerr << "error: non-macro statement detected in " << sql_file.string() << "\n";
				std::cerr << "  macroduck extensions may only contain CREATE MACRO / CREATE TABLE MACRO statements.\n";
				return 1;
			}
		}
		combined << content << "\n";
	}

	if (options.run_duckdb) {
		const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
		const fs::path tmp_sql = fs::temp_directory_path() / ("macroduck_check_" + std::to_string(now) + ".sql");
		std::string write_err;
		if (!write_text(tmp_sql, combined.str(), write_err)) {
			std::cerr << "error: " << write_err << "\n";
			return 1;
		}
		const auto proc = run_process({options.duckdb_bin, ":memory:", "-bail", "-batch", "-no-init", "-f", tmp_sql.string()});
		std::error_code ec;
		fs::remove(tmp_sql, ec);
		if (!proc.error.empty() || proc.exit_code != 0) {
			std::cerr << "error: DuckDB validation failed:\n"
			          << (proc.error.empty() ? proc.stderr_text : proc.error) << "\n";
			return 1;
		}
	}

	std::cout << "ok: " << manifest.name << " (" << sql_files.size() << " SQL file"
	          << (sql_files.size() == 1 ? "" : "s") << " checked)\n";
	return 0;
}

int cmd_test(const TestOptions &options) {
	Manifest manifest;
	std::string err;
	if (!load_project_manifest(options.dir, manifest, err)) {
		std::cerr << "error: " << err << "\n";
		return 1;
	}

	const fs::path test_dir = options.dir / "test/sql";
	if (!fs::is_directory(test_dir)) {
		std::cerr << "error: test directory does not exist: " << test_dir.string() << "\n";
		return 1;
	}

	std::vector<fs::path> test_files;
	for (const auto &entry : fs::directory_iterator(test_dir)) {
		if (entry.is_regular_file() && entry.path().extension() == ".test") {
			test_files.push_back(entry.path());
		}
	}
	std::sort(test_files.begin(), test_files.end());
	if (test_files.empty()) {
		std::cerr << "error: no .test files found in " << test_dir.string() << "\n";
		return 1;
	}

	SltRunOptions run_opts;
	run_opts.duckdb_bin = options.duckdb_bin;
	run_opts.extension_name = manifest.name;
	run_opts.extension_path = options.extension_path;
	run_opts.sql_files = resolve_sql_files(options.dir, manifest);
	run_opts.dedicated_schema = manifest.dedicated_schema;

	std::size_t total_passed = 0;
	std::size_t total_failed = 0;
	for (const auto &test_file : test_files) {
		const auto res = run_sqllogictest_file(test_file, run_opts);
		total_passed += res.passed;
		total_failed += res.failures.size();
		if (res.failures.empty()) {
			std::cout << "PASS " << test_file.string() << " (" << res.passed << " checks)\n";
		} else {
			std::cerr << "FAIL " << test_file.string() << " (" << res.passed << " passed, " << res.failures.size()
			          << " failed)\n";
			for (const auto &f : res.failures) {
				std::cerr << "  line " << f.line << ": " << f.message << "\n";
			}
		}
	}

	std::cout << "Summary: " << total_passed << " passed, " << total_failed << " failed across " << test_files.size()
	          << " test file" << (test_files.size() == 1 ? "" : "s") << "\n";
	return total_failed == 0 ? 0 : 1;
}

static std::string render_description_yml(const DescriptionOptions &options, const Manifest &manifest,
                                          const std::string &repo_ref, std::string &error) {
	if (!is_valid_extension_name(manifest.name)) {
		error = "invalid extension name '" + manifest.name + "'";
		return {};
	}
	if (manifest.repo_github.empty()) {
		error = "repo.github is required in macroduck.toml";
		return {};
	}

	const std::string version = options.version_override.empty() ? manifest.version : options.version_override;

	auto has_placeholder = [](const std::string &val, const std::string &needle) {
		return val.find(needle) != std::string::npos;
	};

	std::ostringstream out;
	if (options.with_comments) {
		out << "# DuckDB Community Extensions descriptor for '" << manifest.name << "'\n";
		out << "# To publish, copy this file to:\n";
		out << "#   extensions/" << manifest.name << "/description.yml\n";
		out << "# in a pull request to https://github.com/duckdb/community-extensions\n";
		out << "#\n";
		out << "# Review any '# EDIT:' comments below before submitting.\n\n";
	}

	out << "extension:\n";
	out << "  name: " << manifest.name << "\n";
	out << "  description: " << yaml_quote(manifest.description) << "\n";
	out << "  version: " << version << "\n";
	out << "  language: SQL & C++\n";
	out << "  build: cmake\n";
	out << "  license: " << manifest.license << "\n";
	if (!manifest.excluded_platforms.empty()) {
		out << "  excluded_platforms: " << yaml_quote(manifest.excluded_platforms) << "\n";
	}
	if (!manifest.maintainers.empty()) {
		bool placeholder_maintainer = false;
		for (const auto &m : manifest.maintainers) {
			if (has_placeholder(m, "your-github-handle")) {
				placeholder_maintainer = true;
			}
		}
		out << "  maintainers:";
		if (options.with_comments && placeholder_maintainer) {
			out << " # EDIT: replace with your GitHub username(s)";
		}
		out << "\n";
		for (const auto &m : manifest.maintainers) {
			out << "    - " << m << "\n";
		}
	}
	out << "\nrepo:\n";
	out << "  github: " << manifest.repo_github;
	if (options.with_comments && has_placeholder(manifest.repo_github, "your-extension")) {
		out << " # EDIT: replace with your owner/repo";
	}
	out << "\n";
	out << "  ref: " << repo_ref;
	if (options.with_comments && repo_ref == "main") {
		out << " # EDIT: replace with a full 40-char commit SHA before submitting";
	}
	out << "\n";
	if (!manifest.docs_hello_world.empty() || !manifest.docs_extended_description.empty()) {
		out << "\ndocs:\n";
		if (!manifest.docs_hello_world.empty()) {
			out << "  hello_world: |";
			if (options.with_comments) {
				out << " # EDIT: customize example query for the docs page";
			}
			out << "\n";
			std::istringstream iss(manifest.docs_hello_world);
			std::string line;
			while (std::getline(iss, line)) {
				out << "    " << line << "\n";
			}
		}
		if (!manifest.docs_extended_description.empty()) {
			out << "  extended_description: |";
			if (options.with_comments) {
				out << " # EDIT: expand with usage notes and macro reference";
			}
			out << "\n";
			std::istringstream iss(manifest.docs_extended_description);
			std::string line;
			while (std::getline(iss, line)) {
				out << "    " << line << "\n";
			}
		}
	}
	return out.str();
}

std::string render_description_yml(const DescriptionOptions &options, std::string &error) {
	Manifest manifest;
	if (!load_project_manifest(options.dir, manifest, error)) {
		return {};
	}
	const auto &repo_ref = options.ref_override.empty() ? manifest.repo_ref : options.ref_override;
	return render_description_yml(options, manifest, repo_ref, error);
}

int cmd_description(const DescriptionOptions &options) {
	std::string err;
	Manifest manifest;
	if (!load_project_manifest(options.dir, manifest, err)) {
		std::cerr << "error: " << err << "\n";
		return 1;
	}

	std::string effective_ref = options.ref_override.empty() ? manifest.repo_ref : options.ref_override;
	if (options.ref_override.empty() && effective_ref == "main") {
		auto git = run_process({"git", "rev-parse", "--verify", "HEAD"}, options.dir);
		auto &sha = git.stdout_text;
		while (!sha.empty() && (sha.back() == '\r' || sha.back() == '\n')) {
			sha.pop_back();
		}
		if (git.exit_code == 0 && sha.size() == 40 && sha.find_first_not_of("0123456789abcdef") == std::string::npos) {
			effective_ref = sha;
		}
	}

	const std::string yml = render_description_yml(options, manifest, effective_ref, err);
	if (!err.empty()) {
		std::cerr << "error: " << err << "\n";
		return 1;
	}

	if (manifest.repo_github.find("your-extension") != std::string::npos) {
		std::cerr << "note: repo.github still uses placeholder '" << manifest.repo_github
		          << "'; update macroduck.toml before submitting.\n";
	}
	for (const auto &m : manifest.maintainers) {
		if (m.find("your-github-handle") != std::string::npos) {
			std::cerr << "note: extension.maintainers still uses placeholder '" << m
			          << "'; update macroduck.toml before submitting.\n";
			break;
		}
	}
	if (effective_ref == "main") {
		std::cerr << "note: repo.ref is 'main'; pass --ref <commit-sha> for duckdb/community-extensions submissions.\n";
	}

	if (options.out_path.empty()) {
		std::cout << yml;
		return 0;
	}
	if (!write_text(options.out_path, yml, err)) {
		std::cerr << "error: " << err << "\n";
		return 1;
	}
	std::cout << "Wrote " << options.out_path.string() << "\n";
	return 0;
}

} // namespace macroduck::cli
