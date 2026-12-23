#include "sqllogictest.hpp"

#include "process.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <sstream>
#include <vector>

namespace macroduck::cli {
namespace {

std::string trim(const std::string &s) {
	std::size_t start = 0;
	while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
		++start;
	}
	std::size_t end = s.size();
	while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
		--end;
	}
	return s.substr(start, end - start);
}

std::vector<std::string> split_ws(const std::string &s) {
	std::vector<std::string> out;
	std::istringstream iss(s);
	std::string tok;
	while (iss >> tok) {
		out.push_back(std::move(tok));
	}
	return out;
}

std::string strip_trailing_cr(std::string s) {
	if (!s.empty() && s.back() == '\r') {
		s.pop_back();
	}
	return s;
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

std::vector<std::string> split_output_lines(const std::string &text) {
	std::vector<std::string> out;
	if (text.empty()) {
		return out;
	}
	std::istringstream iss(text);
	std::string line;
	while (std::getline(iss, line)) {
		out.push_back(strip_trailing_cr(std::move(line)));
	}
	return out;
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

void write_file_strict(const std::filesystem::path &path, const std::string &content) {
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	out << content;
}

std::string read_file_text(const std::filesystem::path &path) {
	std::ifstream in(path, std::ios::binary);
	std::ostringstream oss;
	oss << in.rdbuf();
	return oss.str();
}

struct TempWorkspace {
	std::filesystem::path dir;
	explicit TempWorkspace(const std::string &prefix) {
		const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
		dir = std::filesystem::temp_directory_path() / (prefix + "_" + std::to_string(now));
		std::filesystem::create_directories(dir);
	}
	~TempWorkspace() {
		std::error_code ec;
		std::filesystem::remove_all(dir, ec);
	}
};

std::string ensure_semicolon(std::string sql) {
	sql = trim(sql);
	if (!sql.empty() && sql.back() != ';') {
		sql.push_back(';');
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
	std::size_t i = 0;
	while (i < lines.size()) {
		const std::string t = trim(lines[i]);
		const std::size_t line_no = i + 1;
		if (t.empty() || t.front() == '#') {
			++i;
			continue;
		}

		const auto tokens = split_ws(t);
		if (tokens.empty()) {
			++i;
			continue;
		}

		if (tokens[0] == "mode") {
			if (tokens.size() >= 2 && tokens[1] == "skip") {
				skip_mode = true;
			} else if (tokens.size() >= 2 && tokens[1] == "unskip") {
				skip_mode = false;
			}
			++i;
			continue;
		}

		if (tokens[0] == "require") {
			if (tokens.size() < 2) {
				res.error = source_name + ":" + std::to_string(line_no) + ": 'require' expects an extension name";
				return res;
			}
			if (!skip_mode) {
				SltRecord rec;
				rec.kind = SltKind::Require;
				rec.line = line_no;
				rec.require_ext = tokens[1];
				res.records.push_back(std::move(rec));
			}
			++i;
			continue;
		}

		if (tokens[0] == "statement") {
			if (tokens.size() < 2 || (tokens[1] != "ok" && tokens[1] != "error")) {
				res.error = source_name + ":" + std::to_string(line_no) + ": expected 'statement ok' or 'statement error'";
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
			if (!skip_mode) {
				SltRecord rec;
				rec.kind = is_error ? SltKind::StatementError : SltKind::StatementOk;
				rec.line = line_no;
				rec.sql = join_lines(sql_lines);
				rec.expected = std::move(expected_lines);
				res.records.push_back(std::move(rec));
			}
			continue;
		}

		if (tokens[0] == "query") {
			if (tokens.size() < 2) {
				res.error = source_name + ":" + std::to_string(line_no) + ": 'query' expects column types";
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
			if (!skip_mode) {
				rec.sql = join_lines(sql_lines);
				rec.expected = std::move(expected_lines);
				res.records.push_back(std::move(rec));
			}
			continue;
		}

		// Skip unrecognized directives (e.g., hash-threshold, skipif) gracefully to the next blank line.
		++i;
	}

	res.ok = true;
	return res;
}

SltFileResult run_sqllogictest_file(const std::filesystem::path &test_file, const SltRunOptions &options) {
	SltFileResult result;
	result.path = test_file;

	const std::string content = read_file_text(test_file);
	const auto parsed = parse_sqllogictest(content, test_file.string());
	if (!parsed.ok) {
		result.failures.push_back({1, parsed.error});
		return result;
	}

	TempWorkspace tmp("macroduck_test");
	const std::filesystem::path db_path = tmp.dir / "test.duckdb";
	const std::filesystem::path stmt_path = tmp.dir / "stmt.sql";

	const bool ext_mode = !options.extension_path.empty();
	std::string per_invocation_prefix;

	if (ext_mode) {
		const auto abs_ext = std::filesystem::absolute(options.extension_path).string();
		per_invocation_prefix = "LOAD '" + escape_sql_literal(abs_ext) + "';\n";
	} else {
		std::ostringstream preload;
		if (options.dedicated_schema && !options.extension_name.empty()) {
			preload << "CREATE SCHEMA IF NOT EXISTS " << options.extension_name << ";\n";
			preload << "USE " << options.extension_name << ";\n";
		}
		for (const auto &sql_file : options.sql_files) {
			preload << read_file_text(sql_file) << "\n";
		}
		if (options.dedicated_schema && !options.extension_name.empty()) {
			preload << "USE main;\n";
		}
		const std::filesystem::path preload_path = tmp.dir / "preload.sql";
		write_file_strict(preload_path, preload.str());

		std::vector<std::string> args = {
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

	auto run_sql = [&](const std::string &sql, bool list_mode) -> ProcessResult {
		write_file_strict(stmt_path, per_invocation_prefix + ensure_semicolon(sql) + "\n");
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
			const auto proc = run_sql("LOAD " + rec.require_ext, false);
			if (!proc.error.empty() || proc.exit_code != 0) {
				result.failures.push_back({
				    rec.line,
				    "require " + rec.require_ext + " failed: " +
				        (proc.error.empty() ? trim_trailing_newlines(proc.stderr_text) : proc.error),
				});
			} else {
				++result.passed;
			}
			continue;
		}

		if (rec.kind == SltKind::StatementOk) {
			const auto proc = run_sql(rec.sql, false);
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
			const auto proc = run_sql(rec.sql, false);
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
			const auto proc = run_sql(rec.sql, true);
			if (!proc.error.empty() || proc.exit_code != 0) {
				result.failures.push_back({
				    rec.line,
				    "query failed:\n  SQL: " + rec.sql + "\n  error: " +
				        (proc.error.empty() ? trim_trailing_newlines(proc.stderr_text) : proc.error),
				});
				continue;
			}

			std::vector<std::string> actual = split_output_lines(trim_trailing_newlines(proc.stdout_text));
			std::vector<std::string> expected = rec.expected;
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
