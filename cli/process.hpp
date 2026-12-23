#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace macroduck::cli {

struct ProcessResult {
	int exit_code = -1;
	std::string stdout_text;
	std::string stderr_text;
	std::string error;
};

ProcessResult run_process(const std::vector<std::string> &args, const std::filesystem::path &cwd = {});

} // namespace macroduck::cli
