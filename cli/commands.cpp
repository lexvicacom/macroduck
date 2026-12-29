#include "commands.hpp"

#include "macroduck_vendor.hpp"
#include "macroduck_version.hpp"
#include "process.hpp"
#include "sqllogictest.hpp"
#include "toml_mini.hpp"
#include "util.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <string_view>
#include <vector>

namespace macroduck::cli {
namespace {

namespace fs = std::filesystem;

std::string yaml_quote(std::string_view s) {
	std::string out = "\"";
	for (const char ch : s) {
		const auto uch = static_cast<unsigned char>(ch);
		switch (uch) {
		case '\\':
			out += "\\\\";
			break;
		case '"':
			out += "\\\"";
			break;
		case '\n':
			out += "\\n";
			break;
		case '\r':
			out += "\\r";
			break;
		case '\t':
			out += "\\t";
			break;
		default:
			if (uch < 0x20) {
				char hex[8];
				std::snprintf(hex, sizeof(hex), "\\x%02x", static_cast<unsigned int>(uch));
				out += hex;
			} else {
				out.push_back(static_cast<char>(uch));
			}
			break;
		}
	}
	out.push_back('"');
	return out;
}

bool is_safe_plain_yaml_scalar(std::string_view s) {
	if (s.empty()) {
		return false;
	}
	const std::string low = to_lower_ascii(std::string(s));
	if (low == "true" || low == "false" || low == "null" || low == "yes" || low == "no" || low == "on" ||
	    low == "off" || low == "~") {
		return false;
	}
	const char first = s.front();
	if (first == '-' || first == '?' || first == ':' || first == '.') {
		return false;
	}
	for (const char ch : s) {
		const auto uch = static_cast<unsigned char>(ch);
		const bool ok = std::isalnum(uch) || uch == '_' || uch == '-' || uch == '.' || uch == '/' || uch == '+';
		if (!ok) {
			return false;
		}
	}
	return true;
}

std::string yaml_scalar(std::string_view s) {
	return is_safe_plain_yaml_scalar(s) ? std::string(s) : yaml_quote(s);
}

std::string cmake_quote(std::string_view s) {
	std::string out = "\"";
	for (const char ch : s) {
		switch (ch) {
		case '\\':
			out += "\\\\";
			break;
		case '"':
			out += "\\\"";
			break;
		case '$':
			out += "\\$";
			break;
		case '\n':
			out += "\\n";
			break;
		case '\r':
			out += "\\r";
			break;
		case '\t':
			out += "\\t";
			break;
		default:
			out.push_back(ch);
			break;
		}
	}
	out.push_back('"');
	return out;
}

bool is_ident_start(unsigned char ch) {
	return std::isalpha(ch) || ch == '_' || ch >= 0x80;
}

bool is_ident_char(unsigned char ch) {
	return std::isalnum(ch) || ch == '_' || ch >= 0x80;
}

// Match dollar-quote delimiter ($tag$ or $$) starting at sql[pos].
bool match_dollar_quote_delim(const std::string &sql, std::size_t pos, std::string &delim) {
	if (pos >= sql.size() || sql[pos] != '$') {
		return false;
	}
	std::size_t j = pos + 1;
	if (j < sql.size() && sql[j] == '$') {
		delim = "$$";
		return true;
	}
	if (j >= sql.size() || !is_ident_start(static_cast<unsigned char>(sql[j]))) {
		return false;
	}
	++j;
	while (j < sql.size() && is_ident_char(static_cast<unsigned char>(sql[j]))) {
		++j;
	}
	if (j < sql.size() && sql[j] == '$') {
		delim = sql.substr(pos, j - pos + 1);
		return true;
	}
	return false;
}

bool tokenize_sql_statements(const std::string &sql,
                             std::vector<std::vector<std::string>> &statements,
                             std::string &error) {
	statements.clear();
	std::vector<std::string> current;
	const std::size_t n = sql.size();
	std::size_t i = 0;

	while (i < n) {
		const unsigned char uch = static_cast<unsigned char>(sql[i]);
		if (std::isspace(uch)) {
			++i;
			continue;
		}

		// Line comment: -- ... \n
		if (sql[i] == '-' && i + 1 < n && sql[i + 1] == '-') {
			i += 2;
			while (i < n && sql[i] != '\n') {
				++i;
			}
			continue;
		}

		// Nested block comment: /* ... /* ... */ ... */
		if (sql[i] == '/' && i + 1 < n && sql[i + 1] == '*') {
			i += 2;
			std::size_t depth = 1;
			while (i + 1 < n && depth > 0) {
				if (sql[i] == '/' && sql[i + 1] == '*') {
					++depth;
					i += 2;
				} else if (sql[i] == '*' && sql[i + 1] == '/') {
					--depth;
					i += 2;
				} else {
					++i;
				}
			}
			if (depth > 0) {
				error = "unterminated block comment";
				return false;
			}
			continue;
		}

		// Dollar-quoted string literal: $$...$$ or $tag$...$tag$
		std::string dollar_delim;
		if (sql[i] == '$' && match_dollar_quote_delim(sql, i, dollar_delim)) {
			const std::size_t body_start = i + dollar_delim.size();
			const std::size_t end_pos = sql.find(dollar_delim, body_start);
			if (end_pos == std::string::npos) {
				error = "unterminated dollar-quoted string literal";
				return false;
			}
			current.emplace_back("''");
			i = end_pos + dollar_delim.size();
			continue;
		}

		// Backslash-escaped string literal: e'...' or E'...'
		if ((sql[i] == 'e' || sql[i] == 'E') && i + 1 < n && sql[i + 1] == '\'') {
			i += 2;
			bool closed = false;
			while (i < n) {
				if (sql[i] == '\\') {
					i += 2;
					continue;
				}
				if (sql[i] == '\'' && i + 1 < n && sql[i + 1] == '\'') {
					i += 2;
					continue;
				}
				if (sql[i] == '\'') {
					++i;
					closed = true;
					break;
				}
				++i;
			}
			if (!closed) {
				error = "unterminated escaped string literal";
				return false;
			}
			current.emplace_back("''");
			continue;
		}

		// Standard single-quoted string literal: '...'
		if (sql[i] == '\'') {
			++i;
			bool closed = false;
			while (i < n) {
				if (sql[i] == '\'' && i + 1 < n && sql[i + 1] == '\'') {
					i += 2;
					continue;
				}
				if (sql[i] == '\'') {
					++i;
					closed = true;
					break;
				}
				++i;
			}
			if (!closed) {
				error = "unterminated string literal";
				return false;
			}
			current.emplace_back("''");
			continue;
		}

		// Double-quoted identifier: "..."
		if (sql[i] == '"') {
			++i;
			bool closed = false;
			while (i < n) {
				if (sql[i] == '"' && i + 1 < n && sql[i + 1] == '"') {
					i += 2;
					continue;
				}
				if (sql[i] == '"') {
					++i;
					closed = true;
					break;
				}
				++i;
			}
			if (!closed) {
				error = "unterminated quoted identifier";
				return false;
			}
			current.emplace_back("\"ident\"");
			continue;
		}

		if (sql[i] == ';') {
			if (!current.empty()) {
				statements.push_back(std::move(current));
				current.clear();
			}
			++i;
			continue;
		}

		if (sql[i] == '.' || sql[i] == '(' || sql[i] == ')' || sql[i] == ',') {
			current.emplace_back(1, sql[i]);
			++i;
			continue;
		}

		if (is_ident_char(uch)) {
			const std::size_t start = i;
			++i;
			while (i < n && is_ident_char(static_cast<unsigned char>(sql[i]))) {
				++i;
			}
			current.push_back(to_lower_ascii(sql.substr(start, i - start)));
			continue;
		}

		// Any other operator/punctuation character.
		current.emplace_back(1, sql[i]);
		++i;
	}

	if (!current.empty()) {
		statements.push_back(std::move(current));
	}
	return true;
}

bool validate_comment_on_macro_tokens(const std::vector<std::string> &toks, std::string &error) {
	if (toks.size() < 4 || toks[1] != "on" || toks[2] != "macro") {
		error = "non-macro statement detected (macroduck extensions may only contain CREATE MACRO / CREATE TABLE MACRO / COMMENT ON MACRO statements)";
		return false;
	}
	std::size_t idx = 3;
	if (idx < toks.size() && toks[idx] == "table") {
		++idx;
	}
	if (idx >= toks.size()) {
		error = "incomplete COMMENT ON MACRO statement";
		return false;
	}

	// Count qualification dots in the macro name before IS (e.g., schema.name vs catalog.schema.name).
	std::size_t dots = 0;
	while (idx + 2 < toks.size() && toks[idx + 1] == ".") {
		++dots;
		idx += 2;
	}
	if (dots >= 2) {
		error = "catalog-qualified macro names are not allowed";
		return false;
	}
	++idx;

	if (idx + 1 >= toks.size() || toks[idx] != "is") {
		error = "incomplete COMMENT ON MACRO statement (expected IS <string|NULL>)";
		return false;
	}
	++idx;
	if (toks[idx] != "''" && toks[idx] != "null") {
		error = "COMMENT ON MACRO value must be a string literal or NULL";
		return false;
	}
	if (idx + 1 != toks.size()) {
		error = "unexpected trailing tokens in COMMENT ON MACRO statement";
		return false;
	}
	return true;
}

bool validate_create_macro_tokens(const std::vector<std::string> &toks, std::string &error) {
	if (toks.empty()) {
		return true;
	}
	if (toks[0] == "comment") {
		return validate_comment_on_macro_tokens(toks, error);
	}
	if (toks[0] != "create") {
		error = "non-macro statement detected (macroduck extensions may only contain CREATE MACRO / CREATE TABLE MACRO / COMMENT ON MACRO statements)";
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
	if (idx >= toks.size() || (toks[idx] != "macro" && toks[idx] != "function")) {
		error = "non-macro statement detected (macroduck extensions may only contain CREATE MACRO / CREATE TABLE MACRO / COMMENT ON MACRO statements)";
		return false;
	}
	++idx;
	if (idx + 2 < toks.size() && toks[idx] == "if" && toks[idx + 1] == "not" && toks[idx + 2] == "exists") {
		idx += 3;
	}
	if (idx >= toks.size()) {
		error = "incomplete CREATE MACRO statement";
		return false;
	}

	// Count qualification dots in the macro name before '(' (e.g., schema.name vs catalog.schema.name).
	std::size_t dots = 0;
	while (idx + 2 < toks.size() && toks[idx + 1] == ".") {
		++dots;
		idx += 2;
	}
	if (dots >= 2) {
		error = "catalog-qualified macro names are not allowed";
		return false;
	}
	return true;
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

std::string render_init_toml(const InitOptions &options, const std::vector<std::string> &sql_files) {
	std::ostringstream toml;
	toml << "# Generated by macroduck " << macroduck::kVersion
	     << " - https://github.com/lexvicacom/macroduck (MIT License)\n\n";
	toml << "[extension]\n";
	toml << "name = " << quote_toml_string(options.name) << "\n";
	toml << "version = \"0.1.0\"\n";
	toml << "description = " << quote_toml_string(options.description) << "\n";
	toml << "license = " << quote_toml_string(options.license) << "\n";
	toml << "maintainers = [" << quote_toml_string(options.maintainer) << "]\n";
	toml << "sql_files = [";
	for (std::size_t i = 0; i < sql_files.size(); ++i) {
		if (i > 0) toml << ", ";
		toml << quote_toml_string(sql_files[i]);
	}
	toml << "]\n";
	toml << "dedicated_schema = " << (options.dedicated_schema ? "true" : "false") << "\n";
	toml << "excluded_platforms = " << quote_toml_string(options.excluded_platforms) << "\n";
	if (!options.opt_in_platforms.empty()) {
		toml << "opt_in_platforms = " << quote_toml_string(options.opt_in_platforms) << "\n";
	}
	toml << "\n";
	toml << "[repo]\n";
	toml << "github = " << quote_toml_string(options.repo_github) << "\n";
	toml << "ref = \"main\"\n\n";
	toml << "[docs]\n";
	toml << "hello_world = \"\"\"\n";
	toml << "SELECT " << options.name << "_hello('world');\n";
	toml << "\"\"\"\n";
	toml << "extended_description = " << quote_toml_string(options.description) << "\n";
	return toml.str();
}

std::string render_init_cmake(const InitOptions &options, const std::vector<std::string> &sql_files) {
	std::ostringstream cmake;
	cmake << "# Generated by macroduck " << macroduck::kVersion
	      << " - https://github.com/lexvicacom/macroduck (MIT License)\n";
	cmake << "cmake_minimum_required(VERSION 3.20)\n\n";
	cmake << "if(DEFINED MACRODUCK_SOURCE_DIR AND EXISTS \"${MACRODUCK_SOURCE_DIR}/cmake/macroduck.cmake\")\n";
	cmake << "    include(\"${MACRODUCK_SOURCE_DIR}/cmake/macroduck.cmake\")\n";
	cmake << "else()\n";
	if (options.vendor) {
		cmake << "    include(\"${CMAKE_CURRENT_LIST_DIR}/vendor/macroduck/cmake/macroduck.cmake\")\n";
	} else {
		cmake << "    include(FetchContent)\n";
		cmake << "    FetchContent_Declare(\n";
		cmake << "        macroduck\n";
		const bool is_tag = !options.macroduck_ref.empty() && options.macroduck_ref[0] == 'v';
		if (is_tag) {
			cmake << "        URL https://github.com/" << options.macroduck_repo << "/releases/download/"
			      << options.macroduck_ref << "/macroduck-" << options.macroduck_ref << "-src.tar.gz\n";
		} else {
			cmake << "        URL https://github.com/" << options.macroduck_repo << "/archive/" << options.macroduck_ref
			      << ".tar.gz\n";
		}
		if (!options.macroduck_sha256.empty()) {
			cmake << "        URL_HASH SHA256=" << options.macroduck_sha256 << "\n";
		} else if (is_tag) {
			cmake << "        # URL_HASH SHA256=<paste from release SHA256SUMS.txt>\n";
		}
		cmake << "        DOWNLOAD_EXTRACT_TIMESTAMP TRUE\n";
		cmake << "    )\n";
		cmake << "    FetchContent_MakeAvailable(macroduck)\n";
	}
	cmake << "endif()\n\n";
	cmake << "macroduck_sql_extension(\n";
	cmake << "    NAME " << options.name << "\n";
	cmake << "    VERSION \"0.1.0\"\n";
	cmake << "    DESCRIPTION " << cmake_quote(options.description) << "\n";
	if (options.dedicated_schema) {
		cmake << "    DEDICATED_SCHEMA\n";
	}
	cmake << "    SQL_FILES\n";
	for (const auto &f : sql_files) {
		cmake << "    " << f << "\n";
	}
	cmake << ")\n";
	return cmake.str();
}

std::string render_init_makefile(const InitOptions &options) {
	std::ostringstream mk;
	mk << "# Generated by macroduck " << macroduck::kVersion
	   << " - https://github.com/lexvicacom/macroduck (MIT License)\n";
	mk << "PROJ_DIR := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))\n";
	mk << "EXT_NAME=" << options.name << "\n";
	mk << "EXT_CONFIG=$(PROJ_DIR)extension_config.cmake\n\n";
	mk << "CI_TOOLS_DIR ?= $(PROJ_DIR)extension-ci-tools\n";
	mk << "include $(CI_TOOLS_DIR)/makefiles/duckdb_extension.Makefile\n";
	return mk.str();
}

std::string render_init_extension_config(const InitOptions &options) {
	std::ostringstream cfg;
	cfg << "# Generated by macroduck " << macroduck::kVersion
	    << " - https://github.com/lexvicacom/macroduck (MIT License)\n";
	cfg << "duckdb_extension_load(" << options.name << "\n";
	cfg << "    SOURCE_DIR ${CMAKE_CURRENT_LIST_DIR}\n";
	cfg << "    LOAD_TESTS\n";
	cfg << ")\n";
	return cfg.str();
}

std::string render_init_sql(const InitOptions &options) {
	std::ostringstream sql;
	sql << "-- Generated by macroduck " << macroduck::kVersion
	    << " - https://github.com/lexvicacom/macroduck (MIT License)\n";
	sql << "-- Define your DuckDB SQL macros here.\n";
	sql << "-- Only CREATE MACRO, CREATE TABLE MACRO, and COMMENT ON MACRO [TABLE] statements are allowed.\n\n";
	sql << "CREATE MACRO " << options.name << "_hello(name) AS 'Hello, ' || name || '!';\n";
	return sql.str();
}

std::string render_init_test(const InitOptions &options) {
	std::ostringstream test;
	test << "# Generated by macroduck " << macroduck::kVersion
	     << " - https://github.com/lexvicacom/macroduck (MIT License)\n";
	test << "# name: test/sql/" << options.name << ".test\n";
	test << "# group: [" << options.name << "]\n\n";
	test << "require " << options.name << "\n\n";
	test << "query I\n";
	test << "SELECT " << options.name << "_hello('DuckDB');\n";
	test << "----\n";
	test << "Hello, DuckDB!\n";
	return test.str();
}

std::string render_init_workflow(const InitOptions &options) {
	std::ostringstream wf;
	wf << "# Generated by macroduck " << macroduck::kVersion
	   << " - https://github.com/lexvicacom/macroduck (MIT License)\n";
	wf << "name: ci\n\n";
	wf << "on:\n";
	wf << "  push:\n";
	wf << "    branches: [main]\n";
	wf << "    tags: ['v*']\n";
	wf << "  pull_request:\n\n";
	wf << "jobs:\n";
	wf << "  extension:\n";
	wf << "    uses: " << options.macroduck_repo << "/.github/workflows/sql_extension.yml@" << options.macroduck_ref
	   << "\n";
	wf << "    with:\n";
	wf << "      extension_name: " << options.name << "\n";
	wf << "      macroduck_ref: " << yaml_scalar(options.macroduck_ref) << "\n";
	wf << "      run_native_build: ${{ github.ref_type == 'tag' }}\n";
	wf << "      # Target platforms default to excluded_platforms / opt_in_platforms in macroduck.toml\n";
	wf << "      # publish_release: true       # Attach binaries to GitHub Release (requires permissions: contents: write)\n";
	wf << "      # generate_description: true  # Emit commented description.yml artifact for community-extensions\n";
	wf << "      # Self-signing example: https://github.com/lexvicacom/macroduck/blob/main/examples/package_release.py\n";
	return wf.str();
}

std::string render_init_readme(const InitOptions &options) {
	std::ostringstream readme;
	readme << "# " << options.name << "\n\n";
	readme << options.description << "\n\n";
	readme << "Built with [macroduck](https://github.com/lexvicacom/macroduck) — author your macros in SQL while macroduck and GitHub Actions handle the DuckDB build.\n\n";
	readme << R"markdown(## Develop and build

Install the `macroduck` CLI on macOS (Apple Silicon) or Linux:

```bash
curl -fsSL https://raw.githubusercontent.com/lexvicacom/macroduck/main/scripts/install.sh | sh
```

For Windows and other installation options, see the [macroduck instructions](https://github.com/lexvicacom/macroduck). You will also need `duckdb` on your `PATH` to run tests locally.

1. Edit `sql/macros.sql` to define your macros (only `CREATE MACRO`, `CREATE TABLE MACRO`, and `COMMENT ON MACRO [TABLE]` statements are allowed). If you add more `.sql` files, list them in both `macroduck.toml` (`sql_files`) and `CMakeLists.txt` (`SQL_FILES`).
2. Update `test/sql/)markdown" << options.name << R"markdown(.test` to exercise your macros.
3. Customize `macroduck.toml` with your extension metadata, including your GitHub repository, maintainers, target platforms, and SQL examples.
4. Review `.github/workflows/ci.yml` and adjust the workflow settings for your repository. By default, CI validates and tests your macros and builds unsigned extension binaries when you push a `v*` tag.

Run these commands from your extension checkout to validate and test your macros:

```bash
macroduck check .
macroduck test .
```
)markdown";
	if (options.vendor) {
		readme << "\nTo update the vendored runtime in `vendor/macroduck/` after upgrading the `macroduck` CLI, run `macroduck vendor`.\n";
	}
	readme << R"markdown(
## Try an unsigned build

Push a `v*` tag to build unsigned binaries. Download the native binary for your DuckDB version and platform from the workflow artifacts. To also attach binaries to the GitHub Release, enable `publish_release: true` and grant the workflow `contents: write` permission. Run the command from the download directory and replace the filename with the one you downloaded.

```bash
duckdb -unsigned -c "LOAD './)markdown" << options.name << R"markdown(.duckdb_extension'; SELECT )markdown" << options.name << R"markdown(_hello('DuckDB');"
```

The query returns `Hello, DuckDB!`.

## Distribute a self-signed build

For private distribution, leave `publish_release` disabled in `.github/workflows/ci.yml` and keep native builds enabled for tags. Add a release job that downloads the extension build artifacts and runs MacroDuck's packaging script with the extension name, DuckDB version, and target platforms. Set `DUCKDB_EXTENSION_SIGNING_PK` from an Actions secret containing your signing key. [MacroDuck packaging script](https://github.com/lexvicacom/macroduck/blob/main/examples/package_release.py)

Host the packaged repository tree, including `.well-known/duckdb-extension-repo.json` with the public key. Users register the repository, install `)markdown" << options.name << R"markdown(` from it, and run `LOAD )markdown" << options.name << R"markdown(;`. DuckDB verifies the signature against the registered key. [DuckDB extension distribution](https://duckdb.org/docs/current/extensions/extension_distribution)

## Submit to DuckDB Community Extensions

1. Commit and push the extension source and its updated `macroduck.toml` to your extension repository.
2. Fork [duckdb/community-extensions](https://github.com/duckdb/community-extensions), clone your fork, and create a submission branch.
3. From the root of that branch's checkout, create the module directory and generate its descriptor. Replace `/path/to/your/extension` with the path to your separate extension checkout and `<extension-commit-sha>` with the SHA you pushed in step 1.

   ```bash
   mkdir -p extensions/)markdown" << options.name << R"markdown(
   macroduck description /path/to/your/extension --ref '<extension-commit-sha>' --with-comments --out extensions/)markdown" << options.name << R"markdown(/description.yml
   ```

4. Review the generated descriptor, especially `repo.github` and `repo.ref`. Keep shared metadata in `macroduck.toml` and regenerate the descriptor from the commit you intend to submit whenever that metadata changes. The committed YAML is a snapshot and can drift if you edit the files independently.
5. Commit the descriptor, push your submission branch to your fork, and open a pull request against `duckdb/community-extensions`. Once accepted, DuckDB builds and signs the extension for community distribution. See the [DuckDB publishing guide](https://duckdb.org/community_extensions/development#publishing).

Once the extension is published, try it with:

```sql
INSTALL )markdown" << options.name << R"markdown( FROM community;
LOAD )markdown" << options.name << R"markdown(;
SELECT )markdown" << options.name << R"markdown(_hello('DuckDB');
```
)markdown";
	return readme.str();
}

struct VendorSyncStats {
	std::size_t created = 0;
	std::size_t updated = 0;
	std::size_t unchanged = 0;
	std::string prev_version;
};

bool sync_vendor_bundle(const fs::path &project_dir, VendorSyncStats &stats, std::string &error) {
	const fs::path vendor_dir = project_dir / "vendor" / "macroduck";

	const fs::path version_path = vendor_dir / "VERSION";
	if (fs::exists(version_path)) {
		std::string ver_content;
		std::string read_err;
		if (read_file_text(version_path, ver_content, read_err)) {
			stats.prev_version = trim(ver_content);
		}
	}

	auto write_if_changed = [&](const fs::path &dest, std::string_view content) -> bool {
		if (fs::exists(dest)) {
			std::string existing;
			std::string read_err;
			if (read_file_text(dest, existing, read_err) && existing == content) {
				++stats.unchanged;
				return true;
			}
			if (!write_file_text(dest, std::string(content), error)) {
				return false;
			}
			++stats.updated;
			return true;
		}
		if (!write_file_text(dest, std::string(content), error)) {
			return false;
		}
		++stats.created;
		return true;
	};

	auto vendor_header_for = [](std::string_view rel_path) -> std::string {
		const bool is_cmake = rel_path.size() >= 6 && rel_path.substr(rel_path.size() - 6) == ".cmake";
		const bool is_cpp = (rel_path.size() >= 4 && rel_path.substr(rel_path.size() - 4) == ".cpp") ||
		                    (rel_path.size() >= 4 && rel_path.substr(rel_path.size() - 4) == ".hpp") ||
		                    (rel_path.size() >= 3 && rel_path.substr(rel_path.size() - 3) == ".in");
		if (!is_cmake && !is_cpp) {
			return {};
		}
		const char *prefix = is_cmake ? "# " : "// ";
		std::ostringstream hdr;
		hdr << prefix << "Vendored by macroduck " << macroduck::kVersion
		    << " - https://github.com/lexvicacom/macroduck (MIT License)\n"
		    << prefix << "Do not edit directly; update via `macroduck vendor`.\n\n";
		return hdr.str();
	};

	for (std::size_t i = 0; i < macroduck_vendor::kVendorFileCount; ++i) {
		const auto &vf = macroduck_vendor::kVendorFiles[i];
		const std::string_view raw_content(reinterpret_cast<const char *>(vf.data), vf.size);
		const std::string hdr = vendor_header_for(vf.rel_path);
		const std::string full_content = hdr.empty() ? std::string(raw_content) : (hdr + std::string(raw_content));
		if (!write_if_changed(vendor_dir / vf.rel_path, full_content)) {
			return false;
		}
	}

	const std::string version_content = std::string(macroduck::kVersion) + "\n";
	if (!write_if_changed(version_path, version_content)) {
		return false;
	}
	return true;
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

bool validate_macro_sql_text(const std::string &sql, std::string &error) {
	std::vector<std::vector<std::string>> statements;
	if (!tokenize_sql_statements(sql, statements, error)) {
		return false;
	}
	for (const auto &stmt : statements) {
		if (!validate_create_macro_tokens(stmt, error)) {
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
	InitOptions normalized_opts = options;
	std::string plat_err;
	if (!normalize_platform_list(options.excluded_platforms, normalized_opts.excluded_platforms, plat_err)) {
		std::cerr << "error: --excluded-platforms: " << plat_err << "\n";
		return 1;
	}
	if (!normalize_platform_list(options.opt_in_platforms, normalized_opts.opt_in_platforms, plat_err)) {
		std::cerr << "error: --opt-in-platforms: " << plat_err << "\n";
		return 1;
	}
	const fs::path target_dir =
	    normalized_opts.dir.empty() ? fs::path(normalized_opts.name) : normalized_opts.dir;
	if (fs::exists(target_dir)) {
		if (!fs::is_directory(target_dir) || !fs::is_empty(target_dir)) {
			std::cerr << "error: target directory already exists and is not empty: " << target_dir << "\n";
			return 1;
		}
	}

	const std::vector<std::string> sql_files = {"sql/macros.sql"};
	const std::vector<std::pair<fs::path, std::string>> files = {
	    {target_dir / "macroduck.toml", render_init_toml(normalized_opts, sql_files)},
	    {target_dir / "CMakeLists.txt", render_init_cmake(normalized_opts, sql_files)},
	    {target_dir / "Makefile", render_init_makefile(normalized_opts)},
	    {target_dir / "extension_config.cmake", render_init_extension_config(normalized_opts)},
	    {target_dir / "vcpkg.json", "{\n  \"dependencies\": []\n}\n"},
	    {target_dir / "sql/macros.sql", render_init_sql(normalized_opts)},
	    {target_dir / "test/sql" / (normalized_opts.name + ".test"), render_init_test(normalized_opts)},
	    {target_dir / ".github/workflows/ci.yml", render_init_workflow(normalized_opts)},
	    {target_dir / ".gitignore", "build/\nduckdb/\nextension-ci-tools/\n*.duckdb\n*.duckdb.wal\n"},
	    {target_dir / "README.md", render_init_readme(normalized_opts)},
	};

	std::string err;
	for (const auto &[path, content] : files) {
		if (!write_file_text(path, content, err)) {
			std::cerr << "error: " << err << "\n";
			return 1;
		}
	}

	if (normalized_opts.vendor) {
		VendorSyncStats stats;
		if (!sync_vendor_bundle(target_dir, stats, err)) {
			std::cerr << "error: failed to vendor macroduck runtime: " << err << "\n";
			return 1;
		}
	}

	// Validate generated manifest (e.g. catch conflicting excluded/opt-in platforms).
	Manifest check_manifest;
	if (!load_project_manifest(target_dir, check_manifest, err)) {
		std::cerr << "error: " << err << "\n";
		return 1;
	}

	if (normalized_opts.with_description) {
		DescriptionOptions desc_opts;
		desc_opts.dir = target_dir;
		desc_opts.with_comments = true;
		const std::string yml = render_description_yml(desc_opts, err);
		if (!err.empty()) {
			std::cerr << "error: failed to generate description.yml: " << err << "\n";
			return 1;
		}
		if (!write_file_text(target_dir / "description.yml", yml, err)) {
			std::cerr << "error: " << err << "\n";
			return 1;
		}
	}

	std::cout << "Created macroduck SQL extension '" << normalized_opts.name << "' in " << target_dir.string() << "\n";
	if (normalized_opts.vendor) {
		std::cout << "Vendored macroduck " << macroduck::kVersion << " into "
		          << (target_dir / "vendor" / "macroduck").string() << "\n";
	}
	if (normalized_opts.with_description) {
		std::cout << "Generated " << (target_dir / "description.yml").string()
		          << " (review '# EDIT:' comments before submitting to duckdb/community-extensions)\n";
	}
	return 0;
}

int cmd_vendor(const VendorOptions &options) {
	if (!fs::exists(options.dir) || !fs::is_directory(options.dir)) {
		std::cerr << "error: project directory does not exist: " << options.dir.string() << "\n";
		return 1;
	}
	Manifest manifest;
	std::string err;
	if (!load_project_manifest(options.dir, manifest, err)) {
		std::cerr << "error: " << err << "\n";
		return 1;
	}

	VendorSyncStats stats;
	if (!sync_vendor_bundle(options.dir, stats, err)) {
		std::cerr << "error: failed to sync vendor/macroduck: " << err << "\n";
		return 1;
	}

	const fs::path vendor_dir = options.dir / "vendor" / "macroduck";
	if (!stats.prev_version.empty() && stats.prev_version != macroduck::kVersion) {
		std::cout << "Upgraded " << vendor_dir.string() << " from " << stats.prev_version << " to "
		          << macroduck::kVersion;
	} else {
		std::cout << "Synced " << vendor_dir.string() << " (" << macroduck::kVersion << ")";
	}
	std::cout << ": " << stats.created << " created, " << stats.updated << " updated, " << stats.unchanged
	          << " unchanged\n";

	const fs::path cmake_path = options.dir / "CMakeLists.txt";
	std::string cmake_text;
	if (fs::exists(cmake_path) && read_file_text(cmake_path, cmake_text, err)) {
		if (cmake_text.find("FetchContent") != std::string::npos) {
			std::cout << "Note: " << cmake_path.string()
			          << " still references FetchContent. To use the vendored copy, replace the else() branch with:\n"
			          << "    include(\"${CMAKE_CURRENT_LIST_DIR}/vendor/macroduck/cmake/macroduck.cmake\")\n";
		}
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
		std::string content;
		if (!read_file_text(sql_file, content, err)) {
			std::cerr << "error: " << err << "\n";
			return 1;
		}
		std::string sql_err;
		if (!validate_macro_sql_text(content, sql_err)) {
			std::cerr << "error: invalid SQL in " << sql_file.string() << ": " << sql_err << "\n";
			return 1;
		}
		combined << content << "\n";
	}

	if (options.run_duckdb) {
		TempDir tmp("macroduck_check");
		const fs::path tmp_sql = tmp.path / "combined.sql";
		std::string write_err;
		if (!write_file_text(tmp_sql, combined.str(), write_err)) {
			std::cerr << "error: " << write_err << "\n";
			return 1;
		}
		const auto proc =
		    run_process({options.duckdb_bin, ":memory:", "-bail", "-batch", "-no-init", "-f", tmp_sql.string()});
		if (!proc.error.empty() || proc.exit_code != 0) {
			std::cerr << "error: DuckDB validation failed:\n"
			          << (proc.error.empty() ? proc.stderr_text : proc.error) << "\n";
			return 1;
		}
	}

	if (!options.github_output_path.empty()) {
		std::string existing;
		if (fs::exists(options.github_output_path)) {
			if (!read_file_text(options.github_output_path, existing, err)) {
				std::cerr << "error: " << err << "\n";
				return 1;
			}
			if (!existing.empty() && existing.back() != '\n') {
				existing.push_back('\n');
			}
		}
		std::ostringstream kv;
		kv << existing;
		kv << "manifest_extension_name=" << manifest.name << "\n";
		kv << "manifest_excluded_platforms=" << manifest.excluded_platforms << "\n";
		kv << "manifest_opt_in_platforms=" << manifest.opt_in_platforms << "\n";
		if (!write_file_text(options.github_output_path, kv.str(), err)) {
			std::cerr << "error: " << err << "\n";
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

static std::string render_description_yml(const DescriptionOptions &options,
                                          const Manifest &manifest,
                                          const std::string &repo_ref,
                                          std::string &error) {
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
	out << "  version: " << yaml_scalar(version) << "\n";
	out << "  language: SQL & C++\n";
	out << "  build: cmake\n";
	out << "  license: " << yaml_scalar(manifest.license) << "\n";
	if (!manifest.excluded_platforms.empty()) {
		out << "  excluded_platforms: " << yaml_quote(manifest.excluded_platforms) << "\n";
	}
	if (!manifest.opt_in_platforms.empty()) {
		out << "  opt_in_platforms: " << yaml_quote(manifest.opt_in_platforms) << "\n";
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
			out << "    - " << yaml_scalar(m) << "\n";
		}
	}
	out << "\nrepo:\n";
	out << "  github: " << yaml_scalar(manifest.repo_github);
	if (options.with_comments && has_placeholder(manifest.repo_github, "your-extension")) {
		out << " # EDIT: replace with your owner/repo";
	}
	out << "\n";
	out << "  ref: " << yaml_scalar(repo_ref);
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
				out << "    " << strip_trailing_cr(std::move(line)) << "\n";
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
				out << "    " << strip_trailing_cr(std::move(line)) << "\n";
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
	if (!write_file_text(options.out_path, yml, err)) {
		std::cerr << "error: " << err << "\n";
		return 1;
	}
	std::cout << "Wrote " << options.out_path.string() << "\n";
	return 0;
}

} // namespace macroduck::cli
