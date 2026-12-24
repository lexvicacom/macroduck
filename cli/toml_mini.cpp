#include "toml_mini.hpp"

#include "util.hpp"

#include <cctype>
#include <string_view>
#include <utility>

namespace macroduck::cli {

std::string quote_toml_string(std::string_view s) {
	std::string out = "\"";
	for (const char ch : s) {
		switch (ch) {
		case '\\':
			out += "\\\\";
			break;
		case '"':
			out += "\\\"";
			break;
		case '\b':
			out += "\\b";
			break;
		case '\f':
			out += "\\f";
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

bool normalize_platform_list(std::string_view raw, std::string &out, std::string &err) {
	out.clear();
	std::vector<std::string> seen;
	std::size_t pos = 0;
	while (pos <= raw.size()) {
		const std::size_t semi = raw.find(';', pos);
		const std::string_view slice =
		    (semi == std::string_view::npos) ? raw.substr(pos) : raw.substr(pos, semi - pos);
		const std::string tok = trim(slice);
		if (!tok.empty()) {
			const auto first = static_cast<unsigned char>(tok.front());
			bool valid = (first >= 'a' && first <= 'z') || (first >= '0' && first <= '9');
			for (const char ch : tok) {
				const auto uch = static_cast<unsigned char>(ch);
				if (!((uch >= 'a' && uch <= 'z') || (uch >= '0' && uch <= '9') || uch == '_' || uch == '-')) {
					valid = false;
					break;
				}
			}
			if (!valid) {
				err = "invalid platform identifier '" + tok +
				      "' (use lowercase platform names separated by ';' or a TOML array)";
				return false;
			}
			bool duplicate = false;
			for (const auto &existing : seen) {
				if (existing == tok) {
					duplicate = true;
					break;
				}
			}
			if (!duplicate) {
				seen.push_back(tok);
			}
		}
		if (semi == std::string_view::npos) {
			break;
		}
		pos = semi + 1;
	}
	for (std::size_t i = 0; i < seen.size(); ++i) {
		if (i > 0) {
			out.push_back(';');
		}
		out += seen[i];
	}
	return true;
}

namespace {

struct TomlValue {
	enum class Kind {
		String,
		Bool,
		StringArray,
	};

	Kind kind = Kind::String;
	std::string str;
	bool boolean = false;
	std::vector<std::string> arr;
};

class TomlCursor {
public:
	TomlCursor(std::string_view src, std::string source_name)
	    : src_(src), source_name_(std::move(source_name)) {
	}

	bool eof() const {
		return pos_ >= src_.size();
	}

	char peek(std::size_t offset = 0) const {
		return (pos_ + offset < src_.size()) ? src_[pos_ + offset] : '\0';
	}

	bool starts_with(std::string_view prefix) const {
		return src_.substr(pos_, prefix.size()) == prefix;
	}

	char get() {
		const char ch = src_[pos_++];
		if (ch == '\n') {
			++line_;
		}
		return ch;
	}

	std::size_t line() const {
		return line_;
	}

	std::string format_error(std::size_t err_line, const std::string &msg) const {
		return source_name_ + ":" + std::to_string(err_line) + ": " + msg;
	}

	void skip_horizontal_ws() {
		while (!eof()) {
			const char ch = peek();
			if (ch == ' ' || ch == '\t' || (ch == '\r' && peek(1) == '\n')) {
				if (ch == '\r') {
					break;
				}
				get();
			} else {
				break;
			}
		}
	}

	void skip_ws_and_comments(bool allow_newlines) {
		while (!eof()) {
			const char ch = peek();
			if (ch == ' ' || ch == '\t' || ch == '\r') {
				if (!allow_newlines && ch == '\r' && peek(1) == '\n') {
					break;
				}
				get();
			} else if (allow_newlines && ch == '\n') {
				get();
			} else if (ch == '#') {
				while (!eof() && peek() != '\n') {
					get();
				}
			} else {
				break;
			}
		}
	}

	bool consume_end_of_line(std::string &err) {
		skip_ws_and_comments(false);
		if (eof()) {
			return true;
		}
		if (peek() == '\r' && peek(1) == '\n') {
			get();
			get();
			return true;
		}
		if (peek() == '\n') {
			get();
			return true;
		}
		err = format_error(line_, "unexpected trailing characters");
		return false;
	}

	bool parse_escape(char &out, std::string &err) {
		if (eof()) {
			err = format_error(line_, "unterminated escape sequence");
			return false;
		}
		const char esc = get();
		switch (esc) {
		case 'b':
			out = '\b';
			return true;
		case 'f':
			out = '\f';
			return true;
		case 'n':
			out = '\n';
			return true;
		case 'r':
			out = '\r';
			return true;
		case 't':
			out = '\t';
			return true;
		case '\\':
			out = '\\';
			return true;
		case '"':
			out = '"';
			return true;
		default:
			err = format_error(line_, std::string("unsupported escape sequence '\\") + esc + "'");
			return false;
		}
	}

	bool parse_string(std::string &out, std::string &err) {
		const std::size_t start_line = line_;
		if (starts_with("\"\"\"")) {
			get();
			get();
			get();
			// Immediate newline after opening """ is ignored per TOML spec.
			if (peek() == '\r' && peek(1) == '\n') {
				get();
				get();
			} else if (peek() == '\n') {
				get();
			}
			out.clear();
			while (!eof()) {
				if (peek() == '"') {
					std::size_t quotes = 0;
					while (peek(quotes) == '"') {
						++quotes;
					}
					if (quotes >= 3) {
						if (quotes > 5) {
							err = format_error(line_, "too many consecutive quotes in multiline string");
							return false;
						}
						out.append(quotes - 3, '"');
						for (std::size_t k = 0; k < quotes; ++k) {
							get();
						}
						return true;
					}
				}
				const char ch = get();
				if (ch == '\\') {
					// Line-ending backslash trims optional horizontal whitespace + newline + subsequent whitespace.
					std::size_t look = 0;
					while (peek(look) == ' ' || peek(look) == '\t') {
						++look;
					}
					if (peek(look) == '\n' || (peek(look) == '\r' && peek(look + 1) == '\n')) {
						while (!eof()) {
							const char w = peek();
							if (w == ' ' || w == '\t' || w == '\r' || w == '\n') {
								get();
							} else {
								break;
							}
						}
						continue;
					}
					char decoded = '\0';
					if (!parse_escape(decoded, err)) {
						return false;
					}
					out.push_back(decoded);
					continue;
				}
				if (ch == '\r' && peek() == '\n') {
					get();
					out.push_back('\n');
					continue;
				}
				out.push_back(ch);
			}
			err = format_error(start_line, "unterminated multiline string");
			return false;
		}

		if (starts_with("'''")) {
			get();
			get();
			get();
			if (peek() == '\r' && peek(1) == '\n') {
				get();
				get();
			} else if (peek() == '\n') {
				get();
			}
			out.clear();
			while (!eof()) {
				if (peek() == '\'') {
					std::size_t quotes = 0;
					while (peek(quotes) == '\'') {
						++quotes;
					}
					if (quotes >= 3) {
						if (quotes > 5) {
							err = format_error(line_, "too many consecutive quotes in multiline literal string");
							return false;
						}
						out.append(quotes - 3, '\'');
						for (std::size_t k = 0; k < quotes; ++k) {
							get();
						}
						return true;
					}
				}
				const char ch = get();
				if (ch == '\r' && peek() == '\n') {
					get();
					out.push_back('\n');
					continue;
				}
				out.push_back(ch);
			}
			err = format_error(start_line, "unterminated multiline string");
			return false;
		}

		if (peek() != '"' && peek() != '\'') {
			err = format_error(line_, "expected quoted string");
			return false;
		}
		const char quote = get();
		out.clear();
		while (!eof()) {
			const char ch = peek();
			if (ch == '\n' || ch == '\r') {
				err = format_error(start_line, "unterminated string");
				return false;
			}
			get();
			if (quote == '"' && ch == '\\') {
				char decoded = '\0';
				if (!parse_escape(decoded, err)) {
					return false;
				}
				out.push_back(decoded);
				continue;
			}
			if (ch == quote) {
				return true;
			}
			out.push_back(ch);
		}
		err = format_error(start_line, "unterminated string");
		return false;
	}

	bool parse_array(std::vector<std::string> &out, std::string &err) {
		const std::size_t start_line = line_;
		get(); // '['
		out.clear();
		for (;;) {
			skip_ws_and_comments(true);
			if (eof()) {
				err = format_error(start_line, "unterminated array");
				return false;
			}
			if (peek() == ']') {
				get();
				return true;
			}
			std::string item;
			if (!parse_string(item, err)) {
				return false;
			}
			out.push_back(std::move(item));
			skip_ws_and_comments(true);
			if (eof()) {
				err = format_error(start_line, "unterminated array");
				return false;
			}
			if (peek() == ',') {
				get();
				continue;
			}
			if (peek() == ']') {
				get();
				return true;
			}
			err = format_error(line_, "expected ',' or ']' in array");
			return false;
		}
	}

	bool parse_value(TomlValue &val, std::string &err) {
		skip_horizontal_ws();
		if (eof() || peek() == '\n' || peek() == '\r' || peek() == '#') {
			err = format_error(line_, "expected value after '='");
			return false;
		}
		if (peek() == '"' || peek() == '\'') {
			val.kind = TomlValue::Kind::String;
			return parse_string(val.str, err);
		}
		if (peek() == '[') {
			val.kind = TomlValue::Kind::StringArray;
			return parse_array(val.arr, err);
		}
		std::string word;
		while (!eof() && std::isalpha(static_cast<unsigned char>(peek()))) {
			word.push_back(get());
		}
		if (word == "true" || word == "false") {
			val.kind = TomlValue::Kind::Bool;
			val.boolean = (word == "true");
			return true;
		}
		err = format_error(line_, "expected quoted string, array, or boolean ('true' or 'false')");
		return false;
	}

	bool parse_section_header(std::string &section, std::string &err) {
		const std::size_t hdr_line = line_;
		get(); // '['
		std::string raw;
		while (!eof() && peek() != ']' && peek() != '\n' && peek() != '\r') {
			if (peek() == '[') {
				err = format_error(hdr_line, "nested table array headers are not supported");
				return false;
			}
			raw.push_back(get());
		}
		if (eof() || peek() != ']') {
			err = format_error(hdr_line, "unterminated section header");
			return false;
		}
		get(); // ']'
		section = trim(raw);
		if (section.empty()) {
			err = format_error(hdr_line, "empty section header");
			return false;
		}
		return consume_end_of_line(err);
	}

	bool parse_key(std::string &key, std::string &err) {
		const std::size_t key_line = line_;
		if (peek() == '"' || peek() == '\'') {
			if (!parse_string(key, err)) {
				return false;
			}
		} else {
			std::string raw;
			while (!eof()) {
				const char ch = peek();
				const bool ok = std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-' || ch == '.';
				if (!ok) {
					break;
				}
				raw.push_back(get());
			}
			key = trim(raw);
		}
		skip_horizontal_ws();
		if (eof() || peek() != '=') {
			err = format_error(key_line, "expected key = value");
			return false;
		}
		get(); // '='
		if (key.empty()) {
			err = format_error(key_line, "empty key");
			return false;
		}
		return true;
	}

private:
	std::string_view src_;
	std::string source_name_;
	std::size_t pos_ = 0;
	std::size_t line_ = 1;
};

bool expect_string(const TomlValue &val, std::string &target, std::string &err) {
	if (val.kind != TomlValue::Kind::String) {
		err = "expected quoted string";
		return false;
	}
	target = val.str;
	return true;
}

bool expect_bool(const TomlValue &val, bool &target, std::string &err) {
	if (val.kind != TomlValue::Kind::Bool) {
		err = "expected boolean ('true' or 'false')";
		return false;
	}
	target = val.boolean;
	return true;
}

bool expect_array(const TomlValue &val, std::vector<std::string> &target, std::string &err) {
	if (val.kind != TomlValue::Kind::StringArray) {
		err = "expected array starting with '['";
		return false;
	}
	target = val.arr;
	return true;
}

bool expect_platform_list(const TomlValue &val, std::string &target, std::string &err) {
	if (val.kind == TomlValue::Kind::String) {
		return normalize_platform_list(val.str, target, err);
	}
	if (val.kind == TomlValue::Kind::StringArray) {
		std::string joined;
		for (std::size_t i = 0; i < val.arr.size(); ++i) {
			if (i > 0) {
				joined.push_back(';');
			}
			joined += val.arr[i];
		}
		return normalize_platform_list(joined, target, err);
	}
	err = "expected semicolon-separated string or string array";
	return false;
}

bool assign_field(Manifest &m,
                  const std::string &section,
                  const std::string &key,
                  const TomlValue &value,
                  std::string &err) {
	const std::string full = section.empty() ? key : (section + "." + key);
	if (full == "extension.name" || full == "name") {
		return expect_string(value, m.name, err);
	}
	if (full == "extension.version" || full == "version") {
		return expect_string(value, m.version, err);
	}
	if (full == "extension.description" || full == "description") {
		return expect_string(value, m.description, err);
	}
	if (full == "extension.license" || full == "license") {
		return expect_string(value, m.license, err);
	}
	if (full == "extension.maintainers" || full == "maintainers") {
		return expect_array(value, m.maintainers, err);
	}
	if (full == "extension.sql_files" || full == "sql_files") {
		return expect_array(value, m.sql_files, err);
	}
	if (full == "extension.dedicated_schema" || full == "dedicated_schema") {
		return expect_bool(value, m.dedicated_schema, err);
	}
	if (full == "extension.excluded_platforms" || full == "excluded_platforms") {
		return expect_platform_list(value, m.excluded_platforms, err);
	}
	if (full == "extension.opt_in_platforms" || full == "opt_in_platforms") {
		return expect_platform_list(value, m.opt_in_platforms, err);
	}
	if (full == "repo.github") {
		return expect_string(value, m.repo_github, err);
	}
	if (full == "repo.ref") {
		return expect_string(value, m.repo_ref, err);
	}
	if (full == "docs.hello_world") {
		return expect_string(value, m.docs_hello_world, err);
	}
	if (full == "docs.extended_description") {
		return expect_string(value, m.docs_extended_description, err);
	}
	// Ignore unknown keys cleanly so manifests can stay forward-compatible.
	return true;
}

} // namespace

ParseResult parse_manifest_string(const std::string &content, const std::string &source_name) {
	ParseResult res;
	TomlCursor cur(content, source_name);
	std::string section;

	while (true) {
		cur.skip_ws_and_comments(true);
		if (cur.eof()) {
			break;
		}
		if (cur.peek() == '[') {
			if (!cur.parse_section_header(section, res.error)) {
				return res;
			}
			continue;
		}

		const std::size_t key_line = cur.line();
		std::string key;
		if (!cur.parse_key(key, res.error)) {
			return res;
		}

		TomlValue val;
		if (!cur.parse_value(val, res.error)) {
			return res;
		}
		if (!cur.consume_end_of_line(res.error)) {
			return res;
		}

		std::string field_err;
		if (!assign_field(res.manifest, section, key, val, field_err)) {
			res.error = cur.format_error(key_line, "key '" + key + "': " + field_err);
			return res;
		}
	}

	if (!res.manifest.excluded_platforms.empty() && !res.manifest.opt_in_platforms.empty()) {
		std::size_t pos = 0;
		const std::string &opt = res.manifest.opt_in_platforms;
		const std::string excl_wrapped = ";" + res.manifest.excluded_platforms + ";";
		while (pos <= opt.size()) {
			const std::size_t semi = opt.find(';', pos);
			const std::string tok = (semi == std::string::npos) ? opt.substr(pos) : opt.substr(pos, semi - pos);
			if (!tok.empty() && excl_wrapped.find(";" + tok + ";") != std::string::npos) {
				res.error = source_name + ": platform '" + tok +
				            "' cannot appear in both excluded_platforms and opt_in_platforms "
				            "(remove it from excluded_platforms to enable it)";
				return res;
			}
			if (semi == std::string::npos) {
				break;
			}
			pos = semi + 1;
		}
	}

	res.ok = true;
	return res;
}

ParseResult load_manifest_file(const std::filesystem::path &path) {
	std::string content;
	std::string err;
	if (!read_file_text(path, content, err)) {
		ParseResult res;
		res.error = "failed to open manifest file: " + path.string();
		return res;
	}
	return parse_manifest_string(content, path.string());
}

} // namespace macroduck::cli
