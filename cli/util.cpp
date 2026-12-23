#include "util.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <fstream>
#include <iterator>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cstdlib>
#include <unistd.h>
#endif

namespace macroduck::cli {

std::string trim(std::string_view s) {
	std::size_t start = 0;
	while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
		++start;
	}
	std::size_t end = s.size();
	while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
		--end;
	}
	return std::string(s.substr(start, end - start));
}

std::string to_lower_ascii(std::string s) {
	std::transform(s.begin(), s.end(), s.begin(),
	               [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
	return s;
}

std::string strip_trailing_cr(std::string s) {
	if (!s.empty() && s.back() == '\r') {
		s.pop_back();
	}
	return s;
}

bool read_file_text(const std::filesystem::path &path, std::string &out, std::string &err) {
	std::ifstream in(path, std::ios::binary);
	if (!in) {
		err = "failed to open file for reading: " + path.string();
		return false;
	}
	out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
	if (in.bad() || (!in.eof() && in.fail())) {
		err = "failed while reading file: " + path.string();
		return false;
	}
	return true;
}

bool write_file_text(const std::filesystem::path &path, std::string_view content, std::string &err) {
	std::error_code ec;
	if (path.has_parent_path()) {
		std::filesystem::create_directories(path.parent_path(), ec);
		if (ec) {
			err = "failed to create directory " + path.parent_path().string() + ": " + ec.message();
			return false;
		}
	}
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	if (!out) {
		err = "failed to open file for writing: " + path.string();
		return false;
	}
	if (!content.empty()) {
		out.write(content.data(), static_cast<std::streamsize>(content.size()));
	}
	out.flush();
	if (!out) {
		err = "failed while writing file: " + path.string();
		return false;
	}
	return true;
}

TempDir::TempDir(const std::string &prefix) {
	static std::atomic<std::uint64_t> counter {0};
	const auto base = std::filesystem::temp_directory_path();

#ifndef _WIN32
	std::string tmpl = (base / (prefix + "_XXXXXX")).string();
	std::vector<char> buf(tmpl.begin(), tmpl.end());
	buf.push_back('\0');
	if (char *made = ::mkdtemp(buf.data())) {
		path = made;
		return;
	}
#endif

#ifdef _WIN32
	const auto pid = static_cast<unsigned long>(::GetCurrentProcessId());
#else
	const auto pid = static_cast<unsigned long>(::getpid());
#endif
	for (int attempt = 0; attempt < 64; ++attempt) {
		const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
		const auto seq = counter.fetch_add(1, std::memory_order_relaxed);
		const auto candidate = base / (prefix + "_" + std::to_string(pid) + "_" + std::to_string(now) + "_" +
		                               std::to_string(seq));
		std::error_code ec;
		if (std::filesystem::create_directory(candidate, ec) && !ec) {
			path = candidate;
			return;
		}
	}
	// Fallback if all atomic single-level attempts collided.
	const auto seq = counter.fetch_add(1, std::memory_order_relaxed);
	path = base / (prefix + "_" + std::to_string(pid) + "_fallback_" + std::to_string(seq));
	std::filesystem::create_directories(path);
}

TempDir::~TempDir() {
	if (!path.empty()) {
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
	}
}

} // namespace macroduck::cli
