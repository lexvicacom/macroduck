#include "sqllogictest.hpp"

#include "process.hpp"
#include "util.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <string_view>
#include <vector>

namespace macroduck::cli {
namespace {

std::vector<std::string> split_ws(const std::string &s) {
	std::vector<std::string> out;
	std::istringstream iss(s);
	std::string tok;
	while (iss >> tok) {
		out.push_back(std::move(tok));
	}
	return out;
}

std::string escape_sql_literal(const std::string &s) {
	std::string out;
	out.reserve(s.size() + 2);
	for (const char ch : s) {
		if (ch == '\'') {
			out += "''";
		} else {
			out.push_back(ch);
		}
	}
	return out;
}

std::string escape_sql_ident(const std::string &s) {
	std::string out;
	out.reserve(s.size() + 2);
	for (const char ch : s) {
		if (ch == '"') {
			out += "\"\"";
		} else {
			out.push_back(ch);
		}
	}
	return out;
}

std::string join_lines(const std::vector<std::string> &lines) {
	std::string out;
	for (std::size_t i = 0; i < lines.size(); ++i) {
		if (i > 0) out.push_back('\n');
		out += lines[i];
	}
	return out;
}

std::string trim_trailing_newlines(std::string s) {
	while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) {
		s.pop_back();
	}
	return s;
}

// Split DuckDB -list stdout into rows, stripping only the final row's line terminator
// so trailing empty-string rows are preserved.
std::vector<std::string> split_duckdb_stdout_lines(const std::string &text) {
	if (text.empty()) {
		return {};
	}
	std::string_view sv(text);
	if (!sv.empty() && sv.back() == '\n') {
		sv.remove_suffix(1);
		if (!sv.empty() && sv.back() == '\r') {
			sv.remove_suffix(1);
		}
	}
	std::vector<std::string> out;
	std::size_t start = 0;
	for (;;) {
		const std::size_t nl = sv.find('\n', start);
		if (nl == std::string_view::npos) {
			out.push_back(strip_trailing_cr(std::string(sv.substr(start))));
			break;
		}
		out.push_back(strip_trailing_cr(std::string(sv.substr(start, nl - start))));
		start = nl + 1;
	}
	return out;
}

std::string normalize_expected_row_cells(const std::string &line) {
	std::string out;
	std::size_t start = 0;
	bool first = true;
	for (;;) {
		if (!first) {
			out.push_back('\t');
		}
		first = false;
		const std::size_t tab = line.find('\t', start);
		const std::string cell =
		    (tab == std::string::npos) ? line.substr(start) : line.substr(start, tab - start);
		if (cell != "(empty)") {
			out += cell;
		}
		if (tab == std::string::npos) {
			break;
		}
		start = tab + 1;
	}
	return out;
}

std::vector<std::string> normalize_expected_rows(const std::vector<std::string> &raw_expected, std::size_t num_cols) {
	std::vector<std::string> rows;
	bool any_tabs = false;
	for (const auto &line : raw_expected) {
		if (line.find('\t') != std::string::npos) {
			any_tabs = true;
			break;
		}
	}

	// Support classic sqllogictest one-value-per-line formatting for multi-column queries.
	if (num_cols > 1 && !raw_expected.empty() && !any_tabs && (raw_expected.size() % num_cols == 0)) {
		rows.reserve(raw_expected.size() / num_cols);
		for (std::size_t i = 0; i < raw_expected.size(); i += num_cols) {
			std::string combined;
			for (std::size_t c = 0; c < num_cols; ++c) {
				if (c > 0) combined.push_back('\t');
				combined += raw_expected[i + c];
			}
			rows.push_back(normalize_expected_row_cells(combined));
		}
		return rows;
	}

	rows.reserve(raw_expected.size());
	for (const auto &line : raw_expected) {
		rows.push_back(normalize_expected_row_cells(line));
	}
	return rows;
}

std::vector<std::string> normalize_valuesort(const std::vector<std::string> &lines) {
	std::vector<std::string> tokens;
	for (const auto &line : lines) {
		std::size_t start = 0;
		for (;;) {
			const std::size_t tab = line.find('\t', start);
			if (tab == std::string::npos) {
				tokens.push_back(line.substr(start));
				break;
			}
			tokens.push_back(line.substr(start, tab - start));
			start = tab + 1;
		}
	}
	std::sort(tokens.begin(), tokens.end());
	return tokens;
}

std::string format_diff(const std::vector<std::string> &expected, const std::vector<std::string> &actual) {
	std::ostringstream oss;
	oss << "expected:\n";
	for (const auto &l : expected) {
		oss << "  " << l << "\n";
	}
	oss << "actual:\n";
	for (const auto &l : actual) {
		oss << "  " << l << "\n";
	}
	return oss.str();
}

bool is_valid_col_types(const std::string &col_types) {
	if (col_types.empty()) {
		return false;
	}
	for (const char ch : col_types) {
		const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
		if (up != 'I' && up != 'R' && up != 'T' && up != 'A') {
			return false;
		}
	}
	return true;
}

bool match_dollar_delim(const std::string &sql, std::size_t pos, std::string &delim) {
	if (pos >= sql.size() || sql[pos] != '$') {
		return false;
	}
	std::size_t j = pos + 1;
	if (j < sql.size() && sql[j] == '$') {
		delim = "$$";
		return true;
	}
	if (j >= sql.size() || !(std::isalpha(static_cast<unsigned char>(sql[j])) || sql[j] == '_')) {
		return false;
	}
	++j;
	while (j < sql.size() && (std::isalnum(static_cast<unsigned char>(sql[j])) || sql[j] == '_')) {
		++j;
	}
	if (j < sql.size() && sql[j] == '$') {
		delim = sql.substr(pos, j - pos + 1);
		return true;
	}
	return false;
}

// Ensure SQL ends with a top-level semicolon outside comments/literals.
std::string ensure_semicolon(const std::string &raw_sql) {
	const std::string sql = trim(raw_sql);
	if (sql.empty()) {
		return sql;
	}

	bool saw_token = false;
	bool ends_with_semi = false;
	const std::size_t n = sql.size();
	std::size_t i = 0;

	while (i < n) {
		const unsigned char uch = static_cast<unsigned char>(sql[i]);
		if (std::isspace(uch)) {
			++i;
			continue;
		}
		if (sql[i] == '-' && i + 1 < n && sql[i + 1] == '-') {
			i += 2;
			while (i < n && sql[i] != '\n') {
				++i;
			}
			continue;
		}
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
				i = n;
			}
			continue;
		}
		std::string delim;
		if (sql[i] == '$' && match_dollar_delim(sql, i, delim)) {
			saw_token = true;
			ends_with_semi = false;
			const std::size_t end_pos = sql.find(delim, i + delim.size());
			i = (end_pos == std::string::npos) ? n : (end_pos + delim.size());
			continue;
		}
		if ((sql[i] == 'e' || sql[i] == 'E') && i + 1 < n && sql[i + 1] == '\'') {
			saw_token = true;
			ends_with_semi = false;
			i += 2;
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
					break;
				}
				++i;
			}
			continue;
		}
		if (sql[i] == '\'' || sql[i] == '"') {
			const char q = sql[i++];
			saw_token = true;
			ends_with_semi = false;
			while (i < n) {
				if (sql[i] == q && i + 1 < n && sql[i + 1] == q) {
					i += 2;
					continue;
				}
				if (sql[i] == q) {
					++i;
					break;
				}
				++i;
			}
			continue;
		}

		saw_token = true;
		ends_with_semi = (sql[i] == ';');
		++i;
	}

	if (saw_token && !ends_with_semi) {
		return sql + "\n;";
	}
	return sql;
}

} // namespace

SltParseResult parse_sqllogictest(const std::string &content, const std::string &source_name) {
	SltParseResult res;
	std::istringstream iss(content);
	std::vector<std::string> lines;
	std::string raw;
	while (std::getline(iss, raw)) {
		lines.push_back(strip_trailing_cr(std::move(raw)));
	}

	bool skip_mode = false;
	bool skip_next_record = false;
	std::size_t i = 0;
	while (i < lines.size()) {
		const std::string t = trim(lines[i]);
		const std::size_t line_no = i + 1;
		if (t.empty()) {
			skip_next_record = false;
			++i;
			continue;
		}
		if (t.front() == '#') {
			++i;
			continue;
		}

		const auto tokens = split_ws(t);
		if (tokens.empty()) {
			++i;
			continue;
		}

		if (tokens[0] == "mode") {
			if (tokens.size() < 2) {
				res.error = source_name + ":" + std::to_string(line_no) + ": 'mode' expects an argument";
				return res;
			}
			if (tokens[1] == "skip") {
				skip_mode = true;
			} else if (tokens[1] == "unskip") {
				skip_mode = false;
			}
			++i;
			continue;
		}

		if (tokens[0] == "halt") {
			if (!skip_mode && !skip_next_record) {
				break;
			}
			skip_next_record = false;
			++i;
			continue;
		}

		if (tokens[0] == "hash-threshold") {
			if (tokens.size() < 2) {
				res.error = source_name + ":" + std::to_string(line_no) + ": 'hash-threshold' expects a value";
				return res;
			}
			++i;
			continue;
		}

		if (tokens[0] == "skipif" || tokens[0] == "onlyif") {
			if (tokens.size() < 2) {
				res.error = source_name + ":" + std::to_string(line_no) + ": '" + tokens[0] + "' expects a target";
				return res;
			}
			const std::string target = to_lower_ascii(tokens[1]);
			if (tokens[0] == "skipif" && target == "duckdb") {
				skip_next_record = true;
			} else if (tokens[0] == "onlyif" && target != "duckdb") {
				skip_next_record = true;
			}
			++i;
			continue;
		}

		if (tokens[0] == "require") {
			if (tokens.size() < 2) {
				res.error = source_name + ":" + std::to_string(line_no) + ": 'require' expects an extension name";
				return res;
			}
			if (!skip_mode && !skip_next_record) {
				SltRecord rec;
				rec.kind = SltKind::Require;
				rec.line = line_no;
				rec.require_ext = tokens[1];
				res.records.push_back(std::move(rec));
			}
			skip_next_record = false;
			++i;
			continue;
		}

		if (tokens[0] == "statement") {
			if (tokens.size() < 2 || (tokens[1] != "ok" && tokens[1] != "error")) {
				res.error =
				    source_name + ":" + std::to_string(line_no) + ": expected 'statement ok' or 'statement error'";
				return res;
			}
			const bool is_error = (tokens[1] == "error");
			++i;
			std::vector<std::string> sql_lines;
			std::vector<std::string> expected_lines;
			bool in_expected = false;
			while (i < lines.size()) {
				const std::string cur_trim = trim(lines[i]);
				if (cur_trim.empty()) {
					++i;
					break;
				}
				if (is_error && !in_expected && cur_trim == "----") {
					in_expected = true;
					++i;
					continue;
				}
				if (in_expected) {
					expected_lines.push_back(lines[i]);
				} else {
					sql_lines.push_back(lines[i]);
				}
				++i;
			}
			const std::string sql = join_lines(sql_lines);
			if (trim(sql).empty()) {
				res.error = source_name + ":" + std::to_string(line_no) + ": 'statement' block has empty SQL";
				return res;
			}
			if (!skip_mode && !skip_next_record) {
				SltRecord rec;
				rec.kind = is_error ? SltKind::StatementError : SltKind::StatementOk;
				rec.line = line_no;
				rec.sql = sql;
				rec.expected = std::move(expected_lines);
				res.records.push_back(std::move(rec));
			}
			skip_next_record = false;
			continue;
		}

		if (tokens[0] == "query") {
			if (tokens.size() < 2) {
				res.error = source_name + ":" + std::to_string(line_no) + ": 'query' expects column types";
				return res;
			}
			if (!is_valid_col_types(tokens[1])) {
				res.error = source_name + ":" + std::to_string(line_no) + ": invalid query column types '" +
				            tokens[1] + "' (expected characters from I, R, T, A)";
				return res;
			}
			SltRecord rec;
			rec.kind = SltKind::Query;
			rec.line = line_no;
			rec.col_types = tokens[1];
			if (tokens.size() >= 3) {
				if (tokens[2] == "rowsort") {
					rec.sort_mode = SortMode::RowSort;
				} else if (tokens[2] == "valuesort") {
					rec.sort_mode = SortMode::ValueSort;
				} else {
					rec.sort_mode = SortMode::NoSort;
				}
			}
			++i;
			std::vector<std::string> sql_lines;
			std::vector<std::string> expected_lines;
			bool saw_separator = false;
			while (i < lines.size()) {
				const std::string cur_trim = trim(lines[i]);
				if (cur_trim.empty()) {
					++i;
					break;
				}
				if (!saw_separator && cur_trim == "----") {
					saw_separator = true;
					++i;
					continue;
				}
				if (saw_separator) {
					expected_lines.push_back(lines[i]);
				} else {
					sql_lines.push_back(lines[i]);
				}
				++i;
			}
			if (!saw_separator) {
				res.error =
				    source_name + ":" + std::to_string(line_no) + ": 'query' block is missing '----' result separator";
				return res;
			}
			rec.sql = join_lines(sql_lines);
			if (trim(rec.sql).empty()) {
				res.error = source_name + ":" + std::to_string(line_no) + ": 'query' block has empty SQL";
				return res;
			}
			if (!skip_mode && !skip_next_record) {
				rec.expected = std::move(expected_lines);
				res.records.push_back(std::move(rec));
			}
			skip_next_record = false;
			continue;
		}

		if (skip_mode) {
			++i;
			continue;
		}

		res.error = source_name + ":" + std::to_string(line_no) + ": unrecognized directive '" + tokens[0] + "'";
		return res;
	}

	res.ok = true;
	return res;
}

SltFileResult run_sqllogictest_file(const std::filesystem::path &test_file, const SltRunOptions &options) {
	SltFileResult result;
	result.path = test_file;

	std::string content;
	std::string io_err;
	if (!read_file_text(test_file, content, io_err)) {
		result.failures.push_back({1, io_err});
		return result;
	}

	const auto parsed = parse_sqllogictest(content, test_file.string());
	if (!parsed.ok) {
		result.failures.push_back({1, parsed.error});
		return result;
	}

	TempDir tmp("macroduck_test");
	const std::filesystem::path db_path = tmp.path / "test.duckdb";
	const std::filesystem::path stmt_path = tmp.path / "stmt.sql";

	const bool ext_mode = !options.extension_path.empty();
	std::string per_invocation_prefix;

	if (ext_mode) {
		const auto abs_ext = std::filesystem::absolute(options.extension_path).string();
		per_invocation_prefix = "LOAD '" + escape_sql_literal(abs_ext) + "';\n";
	} else {
		std::ostringstream preload;
		if (options.dedicated_schema && !options.extension_name.empty()) {
			const std::string quoted_schema = "\"" + escape_sql_ident(options.extension_name) + "\"";
			preload << "CREATE SCHEMA IF NOT EXISTS " << quoted_schema << ";\n";
			preload << "USE " << quoted_schema << ";\n";
		}
		for (const auto &sql_file : options.sql_files) {
			std::string sql_text;
			if (!read_file_text(sql_file, sql_text, io_err)) {
				result.failures.push_back({1, io_err});
				return result;
			}
			preload << sql_text << "\n";
		}
		if (options.dedicated_schema && !options.extension_name.empty()) {
			preload << "USE main;\n";
		}
		const std::filesystem::path preload_path = tmp.path / "preload.sql";
		if (!write_file_text(preload_path, preload.str(), io_err)) {
			result.failures.push_back({1, io_err});
			return result;
		}

		const std::vector<std::string> args = {
		    options.duckdb_bin,
		    db_path.string(),
		    "-bail",
		    "-batch",
		    "-no-init",
		    "-f",
		    preload_path.string(),
		};
		const auto proc = run_process(args);
		if (!proc.error.empty() || proc.exit_code != 0) {
			result.failures.push_back({
			    1,
			    "failed to preload SQL files: " +
			        (proc.error.empty() ? trim_trailing_newlines(proc.stderr_text) : proc.error),
			});
			return result;
		}
		if (options.dedicated_schema && !options.extension_name.empty()) {
			per_invocation_prefix = "SET search_path = 'main," + escape_sql_literal(options.extension_name) + "';\n";
		}
	}

	auto run_sql = [&](const std::string &sql, bool list_mode, std::string &write_error) -> ProcessResult {
		if (!write_file_text(stmt_path, per_invocation_prefix + ensure_semicolon(sql) + "\n", write_error)) {
			return {};
		}
		std::vector<std::string> args;
		args.push_back(options.duckdb_bin);
		args.push_back(db_path.string());
		if (ext_mode) {
			args.push_back("-unsigned");
		}
		args.push_back("-bail");
		args.push_back("-batch");
		args.push_back("-no-init");
		if (list_mode) {
			args.push_back("-list");
			args.push_back("-noheader");
			args.push_back("-nullvalue");
			args.push_back("NULL");
			args.push_back("-separator");
			args.push_back("\t");
		}
		args.push_back("-f");
		args.push_back(stmt_path.string());
		return run_process(args);
	};

	for (const auto &rec : parsed.records) {
		if (rec.kind == SltKind::Require) {
			if (!options.extension_name.empty() && rec.require_ext == options.extension_name) {
				++result.skipped;
				continue;
			}
			const std::string load_stmt = "LOAD \"" + escape_sql_ident(rec.require_ext) + "\"";
			std::string write_err;
			const auto proc = run_sql(load_stmt, false, write_err);
			if (!write_err.empty()) {
				result.failures.push_back({rec.line, write_err});
				continue;
			}
			if (!proc.error.empty() || proc.exit_code != 0) {
				result.failures.push_back({
				    rec.line,
				    "require " + rec.require_ext + " failed: " +
				        (proc.error.empty() ? trim_trailing_newlines(proc.stderr_text) : proc.error),
				});
			} else {
				per_invocation_prefix += load_stmt + ";\n";
				++result.passed;
			}
			continue;
		}

		if (rec.kind == SltKind::StatementOk) {
			std::string write_err;
			const auto proc = run_sql(rec.sql, false, write_err);
			if (!write_err.empty()) {
				result.failures.push_back({rec.line, write_err});
				continue;
			}
			if (!proc.error.empty() || proc.exit_code != 0) {
				result.failures.push_back({
				    rec.line,
				    "statement ok failed:\n  SQL: " + rec.sql + "\n  error: " +
				        (proc.error.empty() ? trim_trailing_newlines(proc.stderr_text) : proc.error),
				});
			} else {
				++result.passed;
			}
			continue;
		}

		if (rec.kind == SltKind::StatementError) {
			std::string write_err;
			const auto proc = run_sql(rec.sql, false, write_err);
			if (!write_err.empty()) {
				result.failures.push_back({rec.line, write_err});
				continue;
			}
			if (!proc.error.empty()) {
				result.failures.push_back({rec.line, "failed to invoke duckdb: " + proc.error});
				continue;
			}
			if (proc.exit_code == 0) {
				result.failures.push_back({rec.line, "expected statement error, but succeeded:\n  SQL: " + rec.sql});
				continue;
			}
			const std::string expected_sub = trim(join_lines(rec.expected));
			if (!expected_sub.empty() && proc.stderr_text.find(expected_sub) == std::string::npos) {
				result.failures.push_back({
				    rec.line,
				    "statement error mismatch:\n  expected substring: " + expected_sub +
				        "\n  actual stderr: " + trim_trailing_newlines(proc.stderr_text),
				});
				continue;
			}
			++result.passed;
			continue;
		}

		if (rec.kind == SltKind::Query) {
			std::string write_err;
			const auto proc = run_sql(rec.sql, true, write_err);
			if (!write_err.empty()) {
				result.failures.push_back({rec.line, write_err});
				continue;
			}
			if (!proc.error.empty() || proc.exit_code != 0) {
				result.failures.push_back({
				    rec.line,
				    "query failed:\n  SQL: " + rec.sql + "\n  error: " +
				        (proc.error.empty() ? trim_trailing_newlines(proc.stderr_text) : proc.error),
				});
				continue;
			}

			std::vector<std::string> actual = split_duckdb_stdout_lines(proc.stdout_text);
			std::vector<std::string> expected = normalize_expected_rows(rec.expected, rec.col_types.size());
			if (rec.sort_mode == SortMode::RowSort) {
				std::sort(actual.begin(), actual.end());
				std::sort(expected.begin(), expected.end());
			} else if (rec.sort_mode == SortMode::ValueSort) {
				actual = normalize_valuesort(actual);
				expected = normalize_valuesort(expected);
			}

			if (actual != expected) {
				result.failures.push_back({
				    rec.line,
				    "query result mismatch:\n  SQL: " + rec.sql + "\n" + format_diff(expected, actual),
				});
			} else {
				++result.passed;
			}
		}
	}

	return result;
}

} // namespace macroduck::cli
