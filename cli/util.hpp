#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace macroduck::cli {

std::string trim(std::string_view s);
std::string to_lower_ascii(std::string s);
std::string strip_trailing_cr(std::string s);

bool read_file_text(const std::filesystem::path &path, std::string &out, std::string &err);
bool write_file_text(const std::filesystem::path &path, std::string_view content, std::string &err);

struct TempDir {
	std::filesystem::path path;

	explicit TempDir(const std::string &prefix);
	~TempDir();

	TempDir(const TempDir &) = delete;
	TempDir &operator=(const TempDir &) = delete;
};

} // namespace macroduck::cli
