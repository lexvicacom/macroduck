#include "macroduck/runtime.hpp"
#include "test_embedded_sql.hpp"

#include "duckdb.hpp"
#include "duckdb/common/exception.hpp"
#include "duckdb/main/extension/extension_loader.hpp"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {

void expect(bool cond, const std::string &msg) {
	if (!cond) {
		std::cerr << "RUNTIME TEST FAILED: " << msg << "\n";
		std::exit(1);
	}
}

macroduck::SqlChunk make_chunk(const char *name, const char *sql) {
	return macroduck::SqlChunk {
	    name,
	    reinterpret_cast<const std::uint8_t *>(sql),
	    sql ? std::strlen(sql) : 0,
	};
}

void expect_query_val(duckdb::Connection &con, const std::string &sql, const std::string &expected) {
	auto res = con.Query(sql);
	if (res->HasError()) {
		expect(false, "query failed (" + sql + "): " + res->GetError());
	}
	auto chunk = res->Fetch();
	expect(chunk != nullptr && chunk->size() == 1 && chunk->ColumnCount() >= 1,
	       "expected 1 row from query (" + sql + ")");
	const std::string actual = chunk->GetValue(0, 0).ToString();
	expect(actual == expected, "query (" + sql + ") expected '" + expected + "', got '" + actual + "'");
}

void test_embedded_sample_macros() {
	duckdb::DuckDB db(nullptr);
	duckdb::ExtensionLoader loader(*db.instance, "sample_macros");

	macroduck::RegisterOptions opts;
	opts.description = "Sample macros loaded in-process";
	opts.dedicated_schema = false;
	macroduck::RegisterSqlMacros(loader,
	                             macroduck_generated::kEmbeddedSqlChunks,
	                             macroduck_generated::kEmbeddedSqlChunkCount,
	                             opts);

	duckdb::Connection con(db);
	expect_query_val(con, "SELECT clamp(15, 0, 10)", "10");
	expect_query_val(con, "SELECT safe_slug('Hello, World! 2026')", "hello-world-2026");
	expect_query_val(con, "SELECT md_add(5)", "6");
	expect_query_val(con, "SELECT md_add(5, 10)", "15");
	expect_query_val(con, "SELECT md_add(5, 10, 15)", "30");

	auto tbl_setup = con.Query("CREATE TABLE items AS SELECT * FROM (VALUES ('a', 10), ('b', 30), ('c', 20)) t(k, v)");
	expect(!tbl_setup->HasError(), "failed to create test table");
	expect_query_val(con, "SELECT k FROM top_n('items', 'v', n := 1)", "b");
	expect_query_val(con, "SELECT max_val FROM summary_stats('items', 'v')", "30");
}

void test_conflict_resolution_and_coexistence() {
	duckdb::DuckDB db(nullptr);
	duckdb::ExtensionLoader loader(*db.instance, "conflict_ext");

	// Chunk 1 defines base macros; Chunk 2 tests OR REPLACE (case-insensitive), IF NOT EXISTS, and scalar+table same name.
	const macroduck::SqlChunk chunks[] = {
	    make_chunk("01_base.sql", R"sql(
	        CREATE MACRO greet(name VARCHAR) AS 'hi ' || name;
	        CREATE MACRO keep_me(x) AS x + 1;
	        CREATE MACRO IF NOT EXISTS first_if_not_exists(x) AS x * 10;
	        CREATE MACRO dual_kind() AS 42;
	        CREATE MACRO dual_kind() AS TABLE SELECT 99 AS val;
	    )sql"),
	    make_chunk("02_override.sql", R"sql(
	        CREATE OR REPLACE MACRO GREET(name VARCHAR) AS 'hello ' || name;
	        CREATE MACRO IF NOT EXISTS keep_me(x, y) AS x + y;
	    )sql"),
	};

	macroduck::RegisterSqlMacros(loader, chunks, 2);

	duckdb::Connection con(db);
	expect_query_val(con, "SELECT greet('duck')", "hello duck");
	expect_query_val(con, "SELECT keep_me(5)", "6");
	expect_query_val(con, "SELECT first_if_not_exists(3)", "30");
	expect_query_val(con, "SELECT dual_kind()", "42");
	expect_query_val(con, "SELECT val FROM dual_kind()", "99");

	// IF NOT EXISTS on keep_me must NOT have merged the 2-arg overload.
	auto bad_overload = con.Query("SELECT keep_me(5, 6)");
	expect(bad_overload->HasError(), "CREATE MACRO IF NOT EXISTS should not merge extra overloads");
}

void test_dedicated_schema() {
	duckdb::DuckDB db(nullptr);
	duckdb::ExtensionLoader loader(*db.instance, "scoped_ext");

	const macroduck::SqlChunk chunk = make_chunk("scoped.sql", "CREATE MACRO scoped_double(x BIGINT) AS x * 2;");
	macroduck::RegisterOptions opts;
	opts.description = "Scoped macros";
	opts.dedicated_schema = true;
	macroduck::RegisterSqlMacros(loader, &chunk, 1, opts);

	duckdb::Connection con(db);
	expect_query_val(con, "SELECT scoped_ext.scoped_double(21)", "42");
	expect_query_val(con, "SELECT scoped_double(21)", "42");
}

void test_comments_on_macros() {
	duckdb::DuckDB db(nullptr);
	duckdb::ExtensionLoader loader(*db.instance, "comment_ext");

	const macroduck::SqlChunk chunks[] = {
	    make_chunk("01_comments_first.sql", R"sql(
	        COMMENT ON MACRO dual_kind IS 'Scalar docs';
	        COMMENT ON MACRO TABLE dual_kind IS 'Table docs';
	        COMMENT ON MACRO cleared IS 'Temporary note';
	    )sql"),
	    make_chunk("02_macros.sql", R"sql(
	        CREATE MACRO dual_kind(x) AS x + 1;
	        CREATE MACRO dual_kind(x) AS TABLE SELECT x AS val;
	        CREATE MACRO cleared(x) AS x;
	        COMMENT ON MACRO CLEARED IS NULL;
	    )sql"),
	};

	macroduck::RegisterSqlMacros(loader, chunks, 2);

	duckdb::Connection con(db);
	expect_query_val(con,
	                 "SELECT comment FROM duckdb_functions() WHERE function_name = 'dual_kind' AND function_type = 'macro'",
	                 "Scalar docs");
	expect_query_val(con,
	                 "SELECT comment FROM duckdb_functions() WHERE function_name = 'dual_kind' AND function_type = 'table_macro'",
	                 "Table docs");
	expect_query_val(con,
	                 "SELECT COALESCE(comment, '<null>') FROM duckdb_functions() WHERE function_name = 'cleared'",
	                 "<null>");
}

void test_empty_and_comment_only_chunks() {
	duckdb::DuckDB db(nullptr);
	duckdb::ExtensionLoader loader(*db.instance, "empty_ext");

	macroduck::RegisterSqlMacros(loader, nullptr, 0);

	const macroduck::SqlChunk empty_chunks[] = {
	    {nullptr, nullptr, 0},
	    make_chunk("comments.sql", "-- just a comment\n/* and a block comment */"),
	};
	macroduck::RegisterSqlMacros(loader, empty_chunks, 2);
}

template <typename Fn>
void expect_throws_containing(Fn &&fn, const std::string &substr, const std::string &label) {
	bool threw = false;
	try {
		fn();
	} catch (const duckdb::Exception &ex) {
		threw = true;
		const std::string what = ex.what();
		expect(what.find(substr) != std::string::npos,
		       label + ": expected exception containing '" + substr + "', got: " + what);
	}
	expect(threw, label + ": expected exception, but succeeded");
}

void test_error_cases() {
	// 1. Null chunks pointer with non-zero count
	expect_throws_containing(
	    []() {
		    duckdb::DuckDB db(nullptr);
		    duckdb::ExtensionLoader loader(*db.instance, "err_ext");
		    macroduck::RegisterSqlMacros(loader, nullptr, 1);
	    },
	    "chunks pointer is null",
	    "null chunks pointer");

	// 2. Duplicate macro without OR REPLACE or IF NOT EXISTS
	expect_throws_containing(
	    []() {
		    duckdb::DuckDB db(nullptr);
		    duckdb::ExtensionLoader loader(*db.instance, "err_ext");
		    const macroduck::SqlChunk chunks[] = {
		        make_chunk("a.sql", "CREATE MACRO dup(a) AS a;"),
		        make_chunk("b.sql", "CREATE MACRO DUP(a, b) AS a + b;"),
		    };
		    macroduck::RegisterSqlMacros(loader, chunks, 2);
	    },
	    "duplicate macro definition",
	    "duplicate macro error");

	// 3. Parse error includes chunk name
	expect_throws_containing(
	    []() {
		    duckdb::DuckDB db(nullptr);
		    duckdb::ExtensionLoader loader(*db.instance, "err_ext");
		    const auto chunk = make_chunk("broken.sql", "CREATE MACRO oops( AS ;");
		    macroduck::RegisterSqlMacros(loader, &chunk, 1);
	    },
	    "broken.sql",
	    "parse error chunk name");

	// 4. Non-macro statement rejected
	expect_throws_containing(
	    []() {
		    duckdb::DuckDB db(nullptr);
		    duckdb::ExtensionLoader loader(*db.instance, "err_ext");
		    const auto chunk = make_chunk("bad_stmt.sql", "SELECT 1;");
		    macroduck::RegisterSqlMacros(loader, &chunk, 1);
	    },
	    "only CREATE MACRO / CREATE TABLE MACRO",
	    "non-macro SELECT rejected");

	expect_throws_containing(
	    []() {
		    duckdb::DuckDB db(nullptr);
		    duckdb::ExtensionLoader loader(*db.instance, "err_ext");
		    const auto chunk = make_chunk("bad_create.sql", "CREATE TABLE t(x INT);");
		    macroduck::RegisterSqlMacros(loader, &chunk, 1);
	    },
	    "only CREATE MACRO / CREATE TABLE MACRO",
	    "CREATE TABLE rejected");

	// 5. Catalog-qualified macro name rejected
	expect_throws_containing(
	    []() {
		    duckdb::DuckDB db(nullptr);
		    duckdb::ExtensionLoader loader(*db.instance, "err_ext");
		    const auto chunk = make_chunk("cat.sql", "CREATE MACRO memory.main.foo(x) AS x;");
		    macroduck::RegisterSqlMacros(loader, &chunk, 1);
	    },
	    "catalog-qualified macro names are not allowed",
	    "catalog-qualified macro rejected");

	// 6. Non-macro COMMENT ON rejected
	expect_throws_containing(
	    []() {
		    duckdb::DuckDB db(nullptr);
		    duckdb::ExtensionLoader loader(*db.instance, "err_ext");
		    const auto chunk = make_chunk("bad_comment.sql", "COMMENT ON TABLE t IS 'nope';");
		    macroduck::RegisterSqlMacros(loader, &chunk, 1);
	    },
	    "only CREATE MACRO / CREATE TABLE MACRO",
	    "COMMENT ON TABLE rejected");

	// 7. Catalog-qualified COMMENT ON MACRO rejected
	expect_throws_containing(
	    []() {
		    duckdb::DuckDB db(nullptr);
		    duckdb::ExtensionLoader loader(*db.instance, "err_ext");
		    const auto chunk = make_chunk("cat_comment.sql", "COMMENT ON MACRO memory.main.foo IS 'nope';");
		    macroduck::RegisterSqlMacros(loader, &chunk, 1);
	    },
	    "catalog-qualified macro names are not allowed",
	    "catalog-qualified COMMENT ON MACRO rejected");

	// 8. COMMENT ON MACRO targeting unknown macro rejected
	expect_throws_containing(
	    []() {
		    duckdb::DuckDB db(nullptr);
		    duckdb::ExtensionLoader loader(*db.instance, "err_ext");
		    const auto chunk = make_chunk("missing_comment.sql", "COMMENT ON MACRO does_not_exist IS 'nope';");
		    macroduck::RegisterSqlMacros(loader, &chunk, 1);
	    },
	    "unknown macro",
	    "unknown COMMENT ON MACRO target rejected");

	// 9. Null chunk data pointer with non-zero size rejected
	expect_throws_containing(
	    []() {
		    duckdb::DuckDB db(nullptr);
		    duckdb::ExtensionLoader loader(*db.instance, "err_ext");
		    const macroduck::SqlChunk chunk {"bad_chunk.sql", nullptr, 4};
		    macroduck::RegisterSqlMacros(loader, &chunk, 1);
	    },
	    "null data pointer",
	    "null chunk data with non-zero size rejected");

	// 10. dedicated_schema rejects CREATE MACRO outside dedicated schema
	expect_throws_containing(
	    []() {
		    duckdb::DuckDB db(nullptr);
		    duckdb::ExtensionLoader loader(*db.instance, "scoped_ext");
		    const auto chunk = make_chunk("escape.sql", "CREATE MACRO main.escaped(x) AS x;");
		    macroduck::RegisterOptions opts;
		    opts.dedicated_schema = true;
		    macroduck::RegisterSqlMacros(loader, &chunk, 1, opts);
	    },
	    "outside dedicated schema",
	    "dedicated_schema rejects CREATE MACRO in main");

	// 11. dedicated_schema rejects COMMENT ON MACRO outside dedicated schema
	expect_throws_containing(
	    []() {
		    duckdb::DuckDB db(nullptr);
		    duckdb::ExtensionLoader loader(*db.instance, "scoped_ext");
		    const auto chunk = make_chunk("escape_comment.sql", "COMMENT ON MACRO main.escaped IS 'nope';");
		    macroduck::RegisterOptions opts;
		    opts.dedicated_schema = true;
		    macroduck::RegisterSqlMacros(loader, &chunk, 1, opts);
	    },
	    "outside dedicated schema",
	    "dedicated_schema rejects COMMENT ON MACRO in main");

	// 12. CREATE OR REPLACE MACRO cannot overwrite an existing catalog macro
	expect_throws_containing(
	    []() {
		    duckdb::DuckDB db(nullptr);
		    duckdb::ExtensionLoader first_loader(*db.instance, "first_ext");
		    const auto first_chunk = make_chunk("first.sql", "CREATE MACRO existing_fn(x) AS x;");
		    macroduck::RegisterSqlMacros(first_loader, &first_chunk, 1);

		    duckdb::ExtensionLoader second_loader(*db.instance, "second_ext");
		    const auto chunk = make_chunk("override.sql", "CREATE OR REPLACE MACRO existing_fn(x) AS x + 999;");
		    macroduck::RegisterSqlMacros(second_loader, &chunk, 1);
	    },
	    "existing_fn",
	    "CREATE OR REPLACE MACRO cannot overwrite existing catalog macro");
}

} // namespace

int main() {
	test_embedded_sample_macros();
	test_conflict_resolution_and_coexistence();
	test_dedicated_schema();
	test_comments_on_macros();
	test_empty_and_comment_only_chunks();
	test_error_cases();
	std::cout << "All runtime unit tests passed.\n";
	return 0;
}
