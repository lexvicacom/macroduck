#include "commands.hpp"
#include "macroduck_version.hpp"
#include "process.hpp"
#include "sqllogictest.hpp"
#include "toml_mini.hpp"
#include "util.hpp"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>

using namespace macroduck::cli;

static void expect(bool cond, const std::string &msg) {
	if (!cond) {
		std::cerr << "TEST FAILED: " << msg << "\n";
		std::exit(1);
	}
}

static std::string must_read(const std::filesystem::path &path) {
	std::string text;
	std::string err;
	expect(read_file_text(path, text, err), err);
	return text;
}

static void must_write(const std::filesystem::path &path, const std::string &content) {
	std::string err;
	expect(write_file_text(path, content, err), err);
}

static void test_manifest_parser() {
	const std::string sample = R"toml(
# sample manifest
[extension] # inline section comment
name = "cool_macros"
version = "1.2.3"
description = "Cool \"quoted\" macros"
license = "Apache-2.0"
maintainers = ["alice", "bob"]
sql_files = [
  # comment inside array
  "sql/[a]#1.sql",
  "sql/b.sql",
]
dedicated_schema = true
unknown_future_flag = true

[repo]
github = "acme/cool-macros"
ref = "v1.2.3"

[docs]
hello_world = """ # comment after opening delimiter is NOT valid TOML, so test clean opening below
"""
)toml";
	// Opening """ followed by non-newline `#` should stay inside string body (no false comment stripping),
	// so verify exact spec-compliant behavior separately below.
	(void)sample;

	const std::string valid_sample = R"toml(
# sample manifest
[extension] # section comment
name = "cool_macros"
version = "1.2.3"
description = """5" pipe #1"""
license = "Apache-2.0"
maintainers = ["alice", "bob"]
sql_files = [
  # comment inside multiline array
  "sql/[a]#1.sql",
  "sql/b.sql",
]
dedicated_schema = true

[repo]
github = "acme/cool-macros"
ref = "v1.2.3"

[docs]
hello_world = """
SELECT cool_macros_hi('x'); # keep hash
"""
extended_description = """Line one \
   line one continued "quote at end""""
)toml";

	const auto res = parse_manifest_string(valid_sample, "sample.toml");
	expect(res.ok, res.error);
	expect(res.manifest.name == "cool_macros", "name mismatch");
	expect(res.manifest.version == "1.2.3", "version mismatch");
	expect(res.manifest.description == "5\" pipe #1", "single-line triple-quoted string with quote + hash failed");
	expect(res.manifest.license == "Apache-2.0", "license mismatch");
	expect(res.manifest.maintainers.size() == 2 && res.manifest.maintainers[1] == "bob", "maintainers mismatch");
	expect(res.manifest.sql_files.size() == 2 && res.manifest.sql_files[0] == "sql/[a]#1.sql",
	       "multiline array with ']' and '#' in element failed");
	expect(res.manifest.dedicated_schema, "dedicated_schema mismatch");
	expect(res.manifest.excluded_platforms == "windows_amd64_mingw;wasm_mvp;wasm_eh;wasm_threads",
	       "default excluded_platforms mismatch");
	expect(res.manifest.opt_in_platforms.empty(), "default opt_in_platforms should be empty");
	expect(res.manifest.repo_github == "acme/cool-macros", "repo.github mismatch");
	expect(res.manifest.repo_ref == "v1.2.3", "repo.ref mismatch");
	expect(res.manifest.docs_hello_world == "SELECT cool_macros_hi('x'); # keep hash\n", "docs.hello_world mismatch");
	expect(res.manifest.docs_extended_description == "Line one line one continued \"quote at end\"",
	       "line-ending backslash or 4-quote closing failed: got [" + res.manifest.docs_extended_description + "]");

	// Multiline literal string '''...'''
	const auto lit_res = parse_manifest_string("name = '''raw\\n#literal''''\n", "lit.toml");
	expect(lit_res.ok, lit_res.error);
	expect(lit_res.manifest.name == "raw\\n#literal'", "multiline literal string failed");

	// Platform list parsing (string & array normalization, clearing, opt-in, and conflict detection)
	const auto plat_arr = parse_manifest_string(
	    "[extension]\n"
	    "name = \"p\"\n"
	    "excluded_platforms = [\"windows_amd64_mingw\", \"wasm_mvp\", \"wasm_mvp\"]\n"
	    "opt_in_platforms = \" osx_amd64 ; windows_arm64 \"\n",
	    "plat.toml");
	expect(plat_arr.ok, plat_arr.error);
	expect(plat_arr.manifest.excluded_platforms == "windows_amd64_mingw;wasm_mvp",
	       "array excluded_platforms normalization failed: " + plat_arr.manifest.excluded_platforms);
	expect(plat_arr.manifest.opt_in_platforms == "osx_amd64;windows_arm64",
	       "string opt_in_platforms normalization failed: " + plat_arr.manifest.opt_in_platforms);

	const auto plat_clear = parse_manifest_string("excluded_platforms = \"\"\n", "clear.toml");
	expect(plat_clear.ok && plat_clear.manifest.excluded_platforms.empty(),
	       "empty excluded_platforms should clear defaults");

	expect(!parse_manifest_string("excluded_platforms = \"wasm_mvp,wasm_eh\"\n").ok,
	       "comma-separated platform string should fail");
	expect(!parse_manifest_string("opt_in_platforms = \"wasm_eh\"\n").ok,
	       "opt_in_platforms overlapping default excluded_platforms should fail");

	// Negative TOML cases
	expect(!parse_manifest_string("[extension\nname = \"a\"\n").ok, "unterminated section should fail");
	expect(!parse_manifest_string("[]\n").ok, "empty section should fail");
	expect(!parse_manifest_string("name = \"unterminated\n").ok, "unterminated string should fail");
	expect(!parse_manifest_string("name = \"\"\"unterminated\n").ok, "unterminated multiline string should fail");
	expect(!parse_manifest_string("sql_files = [\"a.sql\"\n").ok, "unterminated array should fail");
	expect(!parse_manifest_string("dedicated_schema = \"true\"\n").ok, "string assigned to bool field should fail");
	expect(!parse_manifest_string("name = true\n").ok, "bool assigned to string field should fail");
	expect(!parse_manifest_string("name = \"ok\" trailing\n").ok, "trailing tokens after string should fail");
}

static void test_extension_name_validation() {
	expect(is_valid_extension_name("sample_macros"), "valid name rejected");
	expect(is_valid_extension_name("a1"), "valid short name rejected");
	expect(!is_valid_extension_name(""), "empty name accepted");
	expect(!is_valid_extension_name("BadName"), "uppercase name accepted");
	expect(!is_valid_extension_name("1abc"), "leading digit accepted");
	expect(!is_valid_extension_name("a-b"), "hyphen accepted");
}

static void test_sql_validator() {
	std::string err;
	// Dollar-quoted strings with semicolons & quotes, nested block comments, e'...' literals, schema-qualified macros
	const std::string valid_sql = R"sql(
		/* outer /* nested ; SELECT 1; */ still comment */
		CREATE MACRO slug(s) AS regexp_replace(s, $$[^a-z0-9;']+$$, '-');
		CREATE OR REPLACE TEMP MACRO esc(s) AS replace(s, e'it\'s;fine', '');
		CREATE MACRO IF NOT EXISTS my_schema.tagged(s) AS regexp_replace(s, $rx$foo;bar'baz$rx$, '');
		CREATE TABLE MACRO tbl_m(x) AS SELECT x;
		COMMENT ON MACRO slug IS 'URL-safe slug helper';
		COMMENT ON MACRO TABLE tbl_m IS $$Returns x; as a row$$;
		COMMENT ON MACRO my_schema.tagged IS NULL;
		CREATE FUNCTION fn_alias(x) AS x + 1;
		-- trailing comment only
	)sql";
	expect(validate_macro_sql_text(valid_sql, err), "valid macro SQL rejected: " + err);

	// Non-macro statements must be rejected
	expect(!validate_macro_sql_text("SELECT 1;", err), "SELECT should be rejected");
	expect(!validate_macro_sql_text("CREATE TABLE t(x INT);", err), "CREATE TABLE should be rejected");
	expect(!validate_macro_sql_text("CREATE VIEW v AS SELECT 1;", err), "CREATE VIEW should be rejected");
	expect(!validate_macro_sql_text("CREATE MACRO ok(x) AS x; DROP MACRO ok;", err), "DROP MACRO should be rejected");
	expect(!validate_macro_sql_text("COMMENT ON TABLE t IS 'nope';", err), "COMMENT ON TABLE should be rejected");
	expect(!validate_macro_sql_text("COMMENT ON VIEW v IS 'nope';", err), "COMMENT ON VIEW should be rejected");
	expect(!validate_macro_sql_text("COMMENT ON MACRO foo IS 123;", err), "non-string COMMENT ON MACRO should fail");
	expect(!validate_macro_sql_text("COMMENT ON MACRO foo;", err), "incomplete COMMENT ON MACRO should fail");

	// Catalog-qualified macro names must be rejected (matching runtime.cpp)
	expect(!validate_macro_sql_text("CREATE MACRO temp.main.foo(x) AS x;", err),
	       "catalog-qualified macro name should be rejected");
	expect(!validate_macro_sql_text("CREATE MACRO \"memory\".\"main\".\"foo\"(x) AS x;", err),
	       "quoted catalog-qualified macro name should be rejected");
	expect(!validate_macro_sql_text("COMMENT ON MACRO temp.main.foo IS 'nope';", err),
	       "catalog-qualified COMMENT ON MACRO should be rejected");

	// Unterminated lexical constructs must be rejected
	expect(!validate_macro_sql_text("CREATE MACRO f() AS 'unterminated;", err), "unterminated string should fail");
	expect(!validate_macro_sql_text("CREATE MACRO f() AS $$unterminated;", err),
	       "unterminated dollar quote should fail");
	expect(!validate_macro_sql_text("/* outer /* inner */ CREATE MACRO f() AS 1;", err),
	       "unterminated nested block comment should fail");
}

static void test_sqllogictest_parser() {
	const std::string sample = R"slt(
# comment
hash-threshold 100
require sample_macros

statement ok
CREATE TABLE t AS SELECT 1 AS x;

onlyif duckdb
query I rowsort
SELECT x FROM t;
----
1

skipif duckdb
statement ok
SELECT should_be_skipped_on_duckdb();

onlyif postgresql
statement ok
SELECT should_be_skipped_for_postgres();

statement error
SELECT nope();
----
Catalog Error

mode skip
unknown_inside_skip_is_ignored
statement ok
SELECT ignored();
mode unskip

halt

unknown_after_halt_is_ignored
)slt";

	const auto res = parse_sqllogictest(sample, "sample.test");
	expect(res.ok, res.error);
	expect(res.records.size() == 4, "expected 4 active records, got " + std::to_string(res.records.size()));
	expect(res.records[0].kind == SltKind::Require && res.records[0].require_ext == "sample_macros", "require record");
	expect(res.records[1].kind == SltKind::StatementOk, "statement ok record");
	expect(res.records[2].kind == SltKind::Query && res.records[2].sort_mode == SortMode::RowSort, "query record");
	expect(res.records[2].expected.size() == 1 && res.records[2].expected[0] == "1", "query expected");
	expect(res.records[3].kind == SltKind::StatementError, "statement error record");
	expect(res.records[3].expected.size() == 1 && res.records[3].expected[0] == "Catalog Error", "error expected");

	// Negative SLT cases (typos and malformed blocks must fail instead of silently passing!)
	expect(!parse_sqllogictest("statment ok\nSELECT 1;\n", "typo.test").ok,
	       "typo 'statment' must fail parsing");
	expect(!parse_sqllogictest("qurey I\nSELECT 1;\n----\n1\n", "typo2.test").ok,
	       "typo 'qurey' must fail parsing");
	expect(!parse_sqllogictest("query I\nSELECT 1;\n", "nosep.test").ok,
	       "query missing '----' separator must fail parsing");
	expect(!parse_sqllogictest("query XYZ\nSELECT 1;\n----\n1\n", "badtypes.test").ok,
	       "invalid column types must fail parsing");
	expect(!parse_sqllogictest("statement ok\n\n", "emptystmt.test").ok,
	       "empty statement SQL must fail parsing");
	expect(!parse_sqllogictest("query I\n----\n1\n", "emptyquery.test").ok,
	       "empty query SQL must fail parsing");
}

static void test_description_and_init_options() {
	TempDir tmp("macroduck_unit");
	const auto &base = tmp.path;
	const auto plain_dir = base / "plain_ext";
	const auto desc_dir = base / "desc_ext";
	const auto tag_dir = base / "tag_ext";
	const auto special_dir = base / "special_ext";

	InitOptions plain_opts;
	plain_opts.name = "plain_ext";
	plain_opts.dir = plain_dir;
	plain_opts.with_description = false;
	expect(cmd_init(plain_opts) == 0, "cmd_init without description failed");
	expect(!std::filesystem::exists(plain_dir / "description.yml"), "unexpected description.yml created");
	const std::string plain_cmake = must_read(plain_dir / "CMakeLists.txt");
	expect(plain_cmake.find("vendor/macroduck/cmake/macroduck.cmake") != std::string::npos,
	       "default CMakeLists.txt should include vendored macroduck.cmake");
	expect(plain_cmake.find("https://github.com/lexvicacom/macroduck (MIT License)") != std::string::npos,
	       "default CMakeLists.txt missing macroduck attribution header");
	expect(plain_cmake.find("FetchContent") == std::string::npos,
	       "default CMakeLists.txt should not use FetchContent");
	expect(std::filesystem::exists(plain_dir / "vendor/macroduck/cmake/macroduck.cmake"),
	       "vendored macroduck.cmake missing");
	expect(must_read(plain_dir / "vendor/macroduck/cmake/macroduck.cmake")
	               .find("# Vendored by macroduck ") != std::string::npos,
	       "vendored macroduck.cmake missing header banner");
	expect(std::filesystem::exists(plain_dir / "vendor/macroduck/cmake/embed_sql.cmake"),
	       "vendored embed_sql.cmake missing");
	expect(std::filesystem::exists(plain_dir / "vendor/macroduck/runtime/src/runtime.cpp"),
	       "vendored runtime.cpp missing");
	expect(must_read(plain_dir / "vendor/macroduck/runtime/src/runtime.cpp")
	               .find("// Vendored by macroduck ") != std::string::npos,
	       "vendored runtime.cpp missing header banner");
	expect(std::filesystem::exists(plain_dir / "vendor/macroduck/runtime/include/macroduck/runtime.hpp"),
	       "vendored runtime.hpp missing");
	expect(std::filesystem::exists(plain_dir / "vendor/macroduck/VERSION"),
	       "vendored VERSION missing");

	// Verify macroduck vendor restores modified vendored files and VERSION
	const std::string orig_runtime = must_read(plain_dir / "vendor/macroduck/runtime/src/runtime.cpp");
	must_write(plain_dir / "vendor/macroduck/runtime/src/runtime.cpp", "// stale\n");
	must_write(plain_dir / "vendor/macroduck/VERSION", "0.0.0\n");
	VendorOptions vendor_opts;
	vendor_opts.dir = plain_dir;
	expect(cmd_vendor(vendor_opts) == 0, "cmd_vendor failed");
	expect(must_read(plain_dir / "vendor/macroduck/runtime/src/runtime.cpp") == orig_runtime,
	       "cmd_vendor did not restore runtime.cpp");
	expect(must_read(plain_dir / "vendor/macroduck/VERSION") == std::string(macroduck::kVersion) + "\n",
	       "cmd_vendor did not update VERSION");

	InitOptions tag_opts;
	tag_opts.name = "tag_ext";
	tag_opts.dir = tag_dir;
	tag_opts.vendor = false;
	tag_opts.macroduck_ref = "v0.1.0";
	tag_opts.macroduck_sha256 = "deadbeef0123456789abcdef0123456789abcdef0123456789abcdef01234567";
	expect(cmd_init(tag_opts) == 0, "cmd_init with --fetch-content tag ref failed");
	expect(!std::filesystem::exists(tag_dir / "vendor"),
	       "--fetch-content init should not create vendor directory");
	const std::string tag_cmake = must_read(tag_dir / "CMakeLists.txt");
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

	const std::string scaffolded = must_read(desc_dir / "description.yml");
	expect(scaffolded.find("extensions/desc_ext/description.yml") != std::string::npos,
	       "scaffolded description.yml missing submission path comment");
	expect(scaffolded.find("# EDIT:") != std::string::npos, "scaffolded description.yml missing EDIT hints");
	expect(scaffolded.find("extension:") != std::string::npos && scaffolded.find("repo:") != std::string::npos,
	       "scaffolded description.yml missing required YAML sections");
	expect(scaffolded.find("excluded_platforms: \"windows_amd64_mingw;wasm_mvp;wasm_eh;wasm_threads\"") !=
	           std::string::npos,
	       "scaffolded description.yml missing default excluded_platforms");

	const auto custom_plat_dir = base / "custom_plat_ext";
	InitOptions custom_plat_opts;
	custom_plat_opts.name = "custom_plat_ext";
	custom_plat_opts.dir = custom_plat_dir;
	custom_plat_opts.excluded_platforms = "";
	custom_plat_opts.opt_in_platforms = "osx_amd64";
	custom_plat_opts.with_description = true;
	expect(cmd_init(custom_plat_opts) == 0, "cmd_init with custom platforms failed");
	const std::string custom_plat_yml = must_read(custom_plat_dir / "description.yml");
	expect(custom_plat_yml.find("excluded_platforms:") == std::string::npos,
	       "empty excluded_platforms should be omitted from description.yml");
	expect(custom_plat_yml.find("opt_in_platforms: \"osx_amd64\"") != std::string::npos,
	       "opt_in_platforms missing from description.yml");

	CheckOptions gh_check;
	gh_check.dir = desc_dir;
	gh_check.run_duckdb = false;
	gh_check.github_output_path = base / "gh_output.txt";
	expect(cmd_check(gh_check) == 0, "cmd_check with github_output_path failed");
	const std::string gh_out = must_read(gh_check.github_output_path);
	expect(gh_out.find("manifest_extension_name=desc_ext\n") != std::string::npos &&
	           gh_out.find("manifest_excluded_platforms=windows_amd64_mingw;wasm_mvp;wasm_eh;wasm_threads\n") !=
	               std::string::npos &&
	           gh_out.find("manifest_opt_in_platforms=\n") != std::string::npos,
	       "unexpected github_output contents: " + gh_out);

	std::string err;
	DescriptionOptions render_plain;
	render_plain.dir = desc_dir;
	render_plain.ref_override = "0123456789abcdef0123456789abcdef01234567";
	render_plain.version_override = "1.2.3";
	render_plain.with_comments = false;
	const std::string plain_yml = render_description_yml(render_plain, err);
	expect(err.empty(), err);
	expect(plain_yml.find("# EDIT:") == std::string::npos, "plain description.yml should not contain EDIT comments");
	expect(plain_yml.find("version: 1.2.3") != std::string::npos, "version override missing");
	expect(plain_yml.find("ref: 0123456789abcdef0123456789abcdef01234567") != std::string::npos,
	       "ref override missing");

	DescriptionOptions render_commented = render_plain;
	render_commented.with_comments = true;
	const std::string commented_yml = render_description_yml(render_commented, err);
	expect(err.empty(), err);
	expect(commented_yml.find("# DuckDB Community Extensions descriptor") != std::string::npos,
	       "commented description.yml missing header");
	expect(commented_yml.find("ref: 0123456789abcdef0123456789abcdef01234567\n") != std::string::npos,
	       "commented description.yml should not warn about non-main ref");

	// Escaping test for special characters in init options -> TOML round-trip, CMake escaping, YAML escaping
	InitOptions special_opts;
	special_opts.name = "special_ext";
	special_opts.dir = special_dir;
	special_opts.description = "Macros for \"JSON\" & ${VARS}\nLine 2";
	special_opts.license = "LicenseRef: Custom #1";
	special_opts.maintainer = "@alice:example";
	special_opts.repo_github = "acme/special_ext";
	special_opts.with_description = true;
	expect(cmd_init(special_opts) == 0, "cmd_init with special chars failed");

	const auto reparsed = load_manifest_file(special_dir / "macroduck.toml");
	expect(reparsed.ok, "reparsing escaped macroduck.toml failed: " + reparsed.error);
	expect(reparsed.manifest.description == special_opts.description, "escaped description round-trip mismatch");
	expect(reparsed.manifest.license == special_opts.license, "escaped license round-trip mismatch");
	expect(reparsed.manifest.maintainers.size() == 1 && reparsed.manifest.maintainers[0] == special_opts.maintainer,
	       "escaped maintainer round-trip mismatch");

	const std::string special_cmake = must_read(special_dir / "CMakeLists.txt");
	expect(special_cmake.find("\\\"JSON\\\"") != std::string::npos &&
	           special_cmake.find("\\${VARS}\\nLine 2") != std::string::npos,
	       "CMakeLists.txt did not escape quotes, ${VARS}, or newline");

	const std::string special_yml = must_read(special_dir / "description.yml");
	expect(special_yml.find("description: \"Macros for \\\"JSON\\\" & ${VARS}\\nLine 2\"") != std::string::npos,
	       "description.yml did not escape quotes/newlines in description");
	expect(special_yml.find("license: \"LicenseRef: Custom #1\"") != std::string::npos,
	       "description.yml did not quote unsafe YAML license scalar");
	expect(special_yml.find("- \"@alice:example\"") != std::string::npos,
	       "description.yml did not quote '@'-prefixed YAML maintainer scalar");
}

static void test_process_runner_and_cli_args() {
	// Empty command check
	const auto empty_res = run_process({});
	expect(!empty_res.error.empty(), "empty run_process should report error");

	// Non-existent binary check
	const auto missing_res = run_process({"/nonexistent_macroduck_binary_xyz"});
	expect(!missing_res.error.empty() || missing_res.exit_code != 0, "nonexistent binary must fail");

#ifdef MACRODUCK_CLI_BIN_PATH
	const std::string cli_bin = MACRODUCK_CLI_BIN_PATH;
	expect(run_process({cli_bin, "--version"}).exit_code == 0, "--version failed");
	expect(run_process({cli_bin, "--help"}).exit_code == 0, "--help failed");
	expect(run_process({cli_bin, "check", "dir1", "dir2"}).exit_code != 0,
	       "check with extra positional arg should fail");
	expect(run_process({cli_bin, "test", "dir1", "dir2"}).exit_code != 0,
	       "test with extra positional arg should fail");
	expect(run_process({cli_bin, "description", "dir1", "dir2"}).exit_code != 0,
	       "description with extra positional arg should fail");
	expect(run_process({cli_bin, "init"}).exit_code != 0, "init without name should fail");
	expect(run_process({cli_bin, "check", "--unknown-flag"}).exit_code != 0, "unknown flag should fail");
#endif

#ifndef _WIN32
	// Stress-test concurrent stdout & stderr (>128 KB each) to ensure no pipe deadlock.
	const auto flood = run_process({
	    "/bin/sh",
	    "-c",
	    "i=0; while [ $i -lt 4000 ]; do "
	    "printf 'stdout_line_0123456789abcdef_%04d\\n' $i; "
	    "printf 'stderr_line_0123456789abcdef_%04d\\n' $i >&2; "
	    "i=$((i+1)); done",
	});
	expect(flood.error.empty() && flood.exit_code == 0, "concurrent pipe flood failed");
	expect(flood.stdout_text.size() > 120000 && flood.stderr_text.size() > 120000,
	       "concurrent pipe flood truncated output");
#endif
}

static void test_duckdb_cli_integration() {
	const auto probe = run_process({"duckdb", "--version"});
	if (!probe.error.empty() || probe.exit_code != 0) {
		std::cout << "note: duckdb CLI not found on PATH; skipping live DuckDB CLI integration test\n";
		return;
	}

	TempDir tmp("macroduck_e2e");
	const auto ext_dir = tmp.path / "ded_ext";

	InitOptions init_opts;
	init_opts.name = "ded_ext";
	init_opts.dir = ext_dir;
	init_opts.dedicated_schema = true;
	expect(cmd_init(init_opts) == 0, "e2e cmd_init failed");

	// Write macros testing dollar-quoting, empty strings, and overloads
	must_write(ext_dir / "sql/macros.sql", R"sql(
CREATE MACRO ded_clean(s VARCHAR) AS regexp_replace(s, $$[;']+$$, '');
CREATE MACRO ded_empty() AS '';
CREATE MACRO ded_pair(a, b) AS a + b;
)sql");

	// Write sqllogictest covering:
	// - empty string single-row and multi-row trailing empty string via (empty)
	// - classic one-value-per-line multi-column query
	// - trailing `-- inline comment` without semicolon
	// - rowsort & valuesort
	// - dedicated schema lookup (unqualified & schema-qualified)
	// - statement error check
	must_write(ext_dir / "test/sql/ded_ext.test", R"slt(
require ded_ext

require json

query T
SELECT ded_clean('a;''b') -- trailing inline comment without semicolon
----
ab

query T
SELECT CASE WHEN json_valid('{"k":1}') THEN 'ok' ELSE 'bad' END;
----
ok

query T
SELECT ded_empty();
----
(empty)

query T
SELECT * FROM (VALUES ('first'), (ded_empty())) t(v);
----
first
(empty)

query IT
SELECT ded_pair(2, 3), ded_ext.ded_clean('x;y');
----
5
xy

query II valuesort
SELECT 10, 2 UNION ALL SELECT 1, 20;
----
1
10
2
20

statement error
SELECT ded_pair(1);
----
does not support the supplied arguments
)slt");

	CheckOptions check_opts;
	check_opts.dir = ext_dir;
	expect(cmd_check(check_opts) == 0, "e2e cmd_check failed");

	TestOptions test_opts;
	test_opts.dir = ext_dir;
	expect(cmd_test(test_opts) == 0, "e2e cmd_test failed");

	// Verify catalog-qualified macro fails cmd_check even before/with DuckDB
	must_write(ext_dir / "sql/macros.sql", "CREATE MACRO temp.main.bad_macro(x) AS x;\n");
	expect(cmd_check(check_opts) != 0, "catalog-qualified macro should fail cmd_check");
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
	test_sql_validator();
	test_sqllogictest_parser();
	test_description_and_init_options();
	test_process_runner_and_cli_args();
	test_duckdb_cli_integration();
	std::cout << "All CLI unit tests passed.\n";
	return 0;
}
