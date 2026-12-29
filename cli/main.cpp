#include "commands.hpp"
#include "macroduck_version.hpp"

#include <iostream>
#include <string>
#include <vector>

namespace {

void print_usage() {
	std::cout << "macroduck " << macroduck::kVersion << " - DuckDB SQL macro extension packager\n\n"
	          << "Usage:\n"
	          << "  macroduck init <name> [--dir <path>] [--description <text>] [--repo <owner/repo>]\n"
	          << "                        [--license <id>] [--maintainer <handle>] [--dedicated-schema]\n"
	          << "                        [--excluded-platforms <list>] [--opt-in-platforms <list>]\n"
	          << "                        [--macroduck-repo <owner/repo>] [--macroduck-ref <ref>]\n"
	          << "                        [--macroduck-sha256 <sha256>] [--fetch-content] [--with-description]\n"
	          << "  macroduck vendor [dir]\n"
	          << "  macroduck check [dir] [--duckdb <path>] [--no-duckdb] [--github-output <path>]\n"
	          << "  macroduck test [dir] [--duckdb <path>] [--extension <path>]\n"
	          << "  macroduck description [dir] [--out <path>] [--ref <ref>] [--version <ver>]\n"
	          << "                              [--with-comments]\n"
	          << "  macroduck --version\n";
}

bool take_flag_value(const std::vector<std::string> &args, std::size_t &i, std::string &out) {
	if (i + 1 >= args.size()) {
		std::cerr << "error: flag '" << args[i] << "' requires a value\n";
		return false;
	}
	out = args[++i];
	return true;
}

} // namespace

int main(int argc, char **argv) {
	if (argc < 2) {
		print_usage();
		return 1;
	}

	const std::string cmd = argv[1];
	std::vector<std::string> args;
	for (int i = 2; i < argc; ++i) {
		args.emplace_back(argv[i]);
	}

	if (cmd == "-h" || cmd == "--help" || cmd == "help") {
		print_usage();
		return 0;
	}

	if (cmd == "-v" || cmd == "-V" || cmd == "--version" || cmd == "version") {
		std::cout << "macroduck " << macroduck::kVersion << "\n";
		return 0;
	}

	if (cmd == "init") {
		macroduck::cli::InitOptions opts;
		for (std::size_t i = 0; i < args.size(); ++i) {
			const std::string &a = args[i];
			if (a == "--dir") {
				std::string val;
				if (!take_flag_value(args, i, val)) return 1;
				opts.dir = val;
			} else if (a == "--description") {
				if (!take_flag_value(args, i, opts.description)) return 1;
			} else if (a == "--repo") {
				if (!take_flag_value(args, i, opts.repo_github)) return 1;
			} else if (a == "--license") {
				if (!take_flag_value(args, i, opts.license)) return 1;
			} else if (a == "--maintainer") {
				if (!take_flag_value(args, i, opts.maintainer)) return 1;
			} else if (a == "--dedicated-schema") {
				opts.dedicated_schema = true;
			} else if (a == "--excluded-platforms") {
				if (!take_flag_value(args, i, opts.excluded_platforms)) return 1;
			} else if (a == "--opt-in-platforms") {
				if (!take_flag_value(args, i, opts.opt_in_platforms)) return 1;
			} else if (a == "--macroduck-repo") {
				if (!take_flag_value(args, i, opts.macroduck_repo)) return 1;
			} else if (a == "--macroduck-ref") {
				if (!take_flag_value(args, i, opts.macroduck_ref)) return 1;
			} else if (a == "--macroduck-sha256") {
				if (!take_flag_value(args, i, opts.macroduck_sha256)) return 1;
			} else if (a == "--fetch-content") {
				opts.vendor = false;
			} else if (a == "--with-description") {
				opts.with_description = true;
			} else if (!a.empty() && a[0] == '-') {
				std::cerr << "error: unknown flag '" << a << "'\n";
				return 1;
			} else if (opts.name.empty()) {
				opts.name = a;
			} else {
				std::cerr << "error: unexpected positional argument '" << a << "'\n";
				return 1;
			}
		}
		if (opts.name.empty()) {
			std::cerr << "error: 'init' requires an extension name\n";
			return 1;
		}
		return macroduck::cli::cmd_init(opts);
	}

	if (cmd == "vendor") {
		macroduck::cli::VendorOptions opts;
		bool dir_set = false;
		for (std::size_t i = 0; i < args.size(); ++i) {
			const std::string &a = args[i];
			if (!a.empty() && a[0] == '-') {
				std::cerr << "error: unknown flag '" << a << "'\n";
				return 1;
			} else if (!dir_set) {
				opts.dir = a;
				dir_set = true;
			} else {
				std::cerr << "error: unexpected positional argument '" << a << "'\n";
				return 1;
			}
		}
		return macroduck::cli::cmd_vendor(opts);
	}

	if (cmd == "check") {
		macroduck::cli::CheckOptions opts;
		bool dir_set = false;
		for (std::size_t i = 0; i < args.size(); ++i) {
			const std::string &a = args[i];
			if (a == "--duckdb") {
				if (!take_flag_value(args, i, opts.duckdb_bin)) return 1;
			} else if (a == "--no-duckdb") {
				opts.run_duckdb = false;
			} else if (a == "--github-output") {
				std::string val;
				if (!take_flag_value(args, i, val)) return 1;
				opts.github_output_path = val;
			} else if (!a.empty() && a[0] == '-') {
				std::cerr << "error: unknown flag '" << a << "'\n";
				return 1;
			} else if (!dir_set) {
				opts.dir = a;
				dir_set = true;
			} else {
				std::cerr << "error: unexpected positional argument '" << a << "'\n";
				return 1;
			}
		}
		return macroduck::cli::cmd_check(opts);
	}

	if (cmd == "test") {
		macroduck::cli::TestOptions opts;
		bool dir_set = false;
		for (std::size_t i = 0; i < args.size(); ++i) {
			const std::string &a = args[i];
			if (a == "--duckdb") {
				if (!take_flag_value(args, i, opts.duckdb_bin)) return 1;
			} else if (a == "--extension") {
				std::string val;
				if (!take_flag_value(args, i, val)) return 1;
				opts.extension_path = val;
			} else if (!a.empty() && a[0] == '-') {
				std::cerr << "error: unknown flag '" << a << "'\n";
				return 1;
			} else if (!dir_set) {
				opts.dir = a;
				dir_set = true;
			} else {
				std::cerr << "error: unexpected positional argument '" << a << "'\n";
				return 1;
			}
		}
		return macroduck::cli::cmd_test(opts);
	}

	if (cmd == "description") {
		macroduck::cli::DescriptionOptions opts;
		bool dir_set = false;
		for (std::size_t i = 0; i < args.size(); ++i) {
			const std::string &a = args[i];
			if (a == "--out") {
				std::string val;
				if (!take_flag_value(args, i, val)) return 1;
				opts.out_path = val;
			} else if (a == "--ref") {
				if (!take_flag_value(args, i, opts.ref_override)) return 1;
			} else if (a == "--version") {
				if (!take_flag_value(args, i, opts.version_override)) return 1;
			} else if (a == "--with-comments") {
				opts.with_comments = true;
			} else if (!a.empty() && a[0] == '-') {
				std::cerr << "error: unknown flag '" << a << "'\n";
				return 1;
			} else if (!dir_set) {
				opts.dir = a;
				dir_set = true;
			} else {
				std::cerr << "error: unexpected positional argument '" << a << "'\n";
				return 1;
			}
		}
		return macroduck::cli::cmd_description(opts);
	}

	std::cerr << "error: unknown command '" << cmd << "'\n";
	print_usage();
	return 1;
}
