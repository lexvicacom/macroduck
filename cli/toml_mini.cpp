#include "toml_mini.hpp"

#include <cctype>
#include <fstream>
#include <sstream>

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

std::string strip_comment(const std::string &line) {
	bool in_double = false;
	bool in_single = false;
	bool escape = false;
	for (std::size_t i = 0; i < line.size(); ++i) {
		const char ch = line[i];
		if (escape) {
			escape = false;
			continue;
		}
		if (in_double && ch == '\\') {
			escape = true;
			continue;
		}
		if (ch == '"' && !in_single) {
			in_double = !in_double;
		} else if (ch == '\'' && !in_double) {
			in_single = !in_single;
		} else if (ch == '#' && !in_double && !in_single) {
			return line.substr(0, i);
		}
	}
	return line;
}

bool parse_string_token(const std::string &raw, std::size_t &pos, std::string &out, std::string &err) {
	while (pos < raw.size() && std::isspace(static_cast<unsigned char>(raw[pos]))) {
		++pos;
	}
	if (pos >= raw.size()) {
		err = "expected string";
		return false;
	}
	const char quote = raw[pos];
	if (quote != '"' && quote != '\'') {
		err = "expected quoted string";
		return false;
	}
	++pos;
	out.clear();
	while (pos < raw.size()) {
		const char ch = raw[pos++];
		if (quote == '"' && ch == '\\') {
			if (pos >= raw.size()) {
				err = "unterminated escape sequence";
				return false;
			}
			const char esc = raw[pos++];
			switch (esc) {
			case 'n':
				out.push_back('\n');
				break;
			case 'r':
				out.push_back('\r');
				break;
			case 't':
				out.push_back('\t');
				break;
			case '\\':
				out.push_back('\\');
				break;
			case '"':
				out.push_back('"');
				break;
			default:
				err = std::string("unsupported escape sequence '\\") + esc + "'";
				return false;
			}
			continue;
		}
		if (ch == quote) {
			return true;
		}
		out.push_back(ch);
	}
	err = "unterminated string";
	return false;
}

bool parse_string_value(const std::string &raw, std::string &out, std::string &err) {
	std::size_t pos = 0;
	if (!parse_string_token(raw, pos, out, err)) {
		return false;
	}
	while (pos < raw.size() && std::isspace(static_cast<unsigned char>(raw[pos]))) {
		++pos;
	}
	if (pos != raw.size()) {
		err = "unexpected trailing characters after string";
		return false;
	}
	return true;
}

bool parse_bool_value(const std::string &raw, bool &out, std::string &err) {
	const std::string t = trim(raw);
	if (t == "true") {
		out = true;
		return true;
	}
	if (t == "false") {
		out = false;
		return true;
	}
	err = "expected boolean ('true' or 'false')";
	return false;
}

bool parse_string_array(const std::string &raw, std::vector<std::string> &out, std::string &err) {
	std::size_t pos = 0;
	while (pos < raw.size() && std::isspace(static_cast<unsigned char>(raw[pos]))) {
		++pos;
	}
	if (pos >= raw.size() || raw[pos] != '[') {
		err = "expected array starting with '['";
		return false;
	}
	++pos;
	out.clear();
	while (true) {
		while (pos < raw.size() && std::isspace(static_cast<unsigned char>(raw[pos]))) {
			++pos;
		}
		if (pos >= raw.size()) {
			err = "unterminated array";
			return false;
		}
		if (raw[pos] == ']') {
			++pos;
			break;
		}
		std::string item;
		if (!parse_string_token(raw, pos, item, err)) {
			return false;
		}
		out.push_back(std::move(item));
		while (pos < raw.size() && std::isspace(static_cast<unsigned char>(raw[pos]))) {
			++pos;
		}
		if (pos >= raw.size()) {
			err = "unterminated array";
			return false;
		}
		if (raw[pos] == ',') {
			++pos;
			continue;
		}
		if (raw[pos] == ']') {
			++pos;
			break;
		}
		err = "expected ',' or ']' in array";
		return false;
	}
	while (pos < raw.size() && std::isspace(static_cast<unsigned char>(raw[pos]))) {
		++pos;
	}
	if (pos != raw.size()) {
		err = "unexpected trailing characters after array";
		return false;
	}
	return true;
}

bool assign_field(Manifest &m,
                  const std::string &section,
                  const std::string &key,
                  const std::string &value,
                  std::string &err) {
	const std::string full = section.empty() ? key : (section + "." + key);
	if (full == "extension.name" || full == "name") {
		return parse_string_value(value, m.name, err);
	}
	if (full == "extension.version" || full == "version") {
		return parse_string_value(value, m.version, err);
	}
	if (full == "extension.description" || full == "description") {
		return parse_string_value(value, m.description, err);
	}
	if (full == "extension.license" || full == "license") {
		return parse_string_value(value, m.license, err);
	}
	if (full == "extension.maintainers" || full == "maintainers") {
		return parse_string_array(value, m.maintainers, err);
	}
	if (full == "extension.sql_files" || full == "sql_files") {
		return parse_string_array(value, m.sql_files, err);
	}
	if (full == "extension.dedicated_schema" || full == "dedicated_schema") {
		return parse_bool_value(value, m.dedicated_schema, err);
	}
	if (full == "extension.excluded_platforms" || full == "excluded_platforms") {
		return parse_string_value(value, m.excluded_platforms, err);
	}
	if (full == "repo.github") {
		return parse_string_value(value, m.repo_github, err);
	}
	if (full == "repo.ref") {
		return parse_string_value(value, m.repo_ref, err);
	}
	if (full == "docs.hello_world") {
		return parse_string_value(value, m.docs_hello_world, err);
	}
	if (full == "docs.extended_description") {
		return parse_string_value(value, m.docs_extended_description, err);
	}
	// Ignore unknown keys cleanly so manifests can stay forward-compatible.
	return true;
}

std::string unescape_multiline_basic(const std::string &raw, std::string &err) {
	std::string out;
	for (std::size_t i = 0; i < raw.size(); ++i) {
		const char ch = raw[i];
		if (ch == '\\') {
			if (i + 1 >= raw.size()) {
				err = "unterminated escape sequence in multiline string";
				return {};
			}
			const char esc = raw[++i];
			switch (esc) {
			case 'n':
				out.push_back('\n');
				break;
			case 'r':
				out.push_back('\r');
				break;
			case 't':
				out.push_back('\t');
				break;
			case '\\':
				out.push_back('\\');
				break;
			case '"':
				out.push_back('"');
				break;
			default:
				err = std::string("unsupported escape sequence '\\") + esc + "'";
				return {};
			}
		} else {
			out.push_back(ch);
		}
	}
	return out;
}

std::string quote_toml_string(const std::string &s) {
	std::string out = "\"";
	for (const char ch : s) {
		switch (ch) {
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
			out.push_back(ch);
			break;
		}
	}
	out.push_back('"');
	return out;
}

} // namespace

ParseResult parse_manifest_string(const std::string &content, const std::string &source_name) {
	ParseResult res;
	std::istringstream iss(content);
	std::string line;
	std::string section;
	std::size_t line_no = 0;

	while (std::getline(iss, line)) {
		++line_no;
		if (!line.empty() && line.back() == '\r') {
			line.pop_back();
		}
		const std::string stripped = trim(strip_comment(line));
		if (stripped.empty()) {
			continue;
		}
		if (stripped.front() == '[') {
			if (stripped.back() != ']') {
				res.error = source_name + ":" + std::to_string(line_no) + ": unterminated section header";
				return res;
			}
			section = trim(stripped.substr(1, stripped.size() - 2));
			if (section.empty()) {
				res.error = source_name + ":" + std::to_string(line_no) + ": empty section header";
				return res;
			}
			continue;
		}

		const std::size_t eq = stripped.find('=');
		if (eq == std::string::npos) {
			res.error = source_name + ":" + std::to_string(line_no) + ": expected key = value";
			return res;
		}
		const std::string key = trim(stripped.substr(0, eq));
		std::string value = trim(stripped.substr(eq + 1));
		if (key.empty()) {
			res.error = source_name + ":" + std::to_string(line_no) + ": empty key";
			return res;
		}

		// Support multiline arrays spanning lines until ']'.
		if (!value.empty() && value.front() == '[' && value.find(']') == std::string::npos) {
			std::string next_line;
			while (std::getline(iss, next_line)) {
				++line_no;
				if (!next_line.empty() && next_line.back() == '\r') {
					next_line.pop_back();
				}
				const std::string next_stripped = trim(strip_comment(next_line));
				if (next_stripped.empty()) {
					continue;
				}
				value.push_back(' ');
				value += next_stripped;
				if (next_stripped.find(']') != std::string::npos) {
					break;
				}
			}
		}

		// Support triple-quoted multiline strings ("""...""" or '''...''').
		if (value.rfind("\"\"\"", 0) == 0 || value.rfind("'''", 0) == 0) {
			const std::string delim = value.substr(0, 3);
			std::string body = value.substr(3);
			std::size_t end_pos = body.find(delim);
			if (end_pos == std::string::npos) {
				if (body.empty()) {
					// Leading newline immediately after opening triple quotes is ignored in TOML.
				} else {
					body.push_back('\n');
				}
				std::string raw_line;
				while (std::getline(iss, raw_line)) {
					++line_no;
					if (!raw_line.empty() && raw_line.back() == '\r') {
						raw_line.pop_back();
					}
					const std::size_t found = raw_line.find(delim);
					if (found != std::string::npos) {
						body += raw_line.substr(0, found);
						end_pos = body.size();
						break;
					}
					body += raw_line;
					body.push_back('\n');
				}
				if (end_pos == std::string::npos) {
					res.error = source_name + ":" + std::to_string(line_no) + ": unterminated multiline string";
					return res;
				}
			} else {
				body = body.substr(0, end_pos);
			}

			std::string err;
			const std::string decoded = delim == "\"\"\"" ? unescape_multiline_basic(body, err) : body;
			if (!err.empty()) {
				res.error = source_name + ":" + std::to_string(line_no) + ": " + err;
				return res;
			}
			value = quote_toml_string(decoded);
		}

		std::string err;
		if (!assign_field(res.manifest, section, key, value, err)) {
			res.error = source_name + ":" + std::to_string(line_no) + ": key '" + key + "': " + err;
			return res;
		}
	}

	res.ok = true;
	return res;
}

ParseResult load_manifest_file(const std::filesystem::path &path) {
	std::ifstream in(path, std::ios::binary);
	if (!in) {
		ParseResult res;
		res.error = "failed to open manifest file: " + path.string();
		return res;
	}
	std::ostringstream oss;
	oss << in.rdbuf();
	return parse_manifest_string(oss.str(), path.string());
}

} // namespace macroduck::cli
