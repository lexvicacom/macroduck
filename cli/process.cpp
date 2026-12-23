#include "process.hpp"

#include <array>
#include <cerrno>
#include <cstring>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace macroduck::cli {

#ifdef _WIN32

namespace {

std::string quote_win_arg(const std::string &arg) {
	if (arg.empty()) {
		return "\"\"";
	}
	if (arg.find_first_of(" \t\"") == std::string::npos) {
		return arg;
	}
	std::string out = "\"";
	std::size_t backslashes = 0;
	for (const char ch : arg) {
		if (ch == '\\') {
			++backslashes;
		} else if (ch == '"') {
			out.append(backslashes * 2 + 1, '\\');
			out.push_back('"');
			backslashes = 0;
		} else {
			out.append(backslashes, '\\');
			out.push_back(ch);
			backslashes = 0;
		}
	}
	out.append(backslashes * 2, '\\');
	out.push_back('"');
	return out;
}

std::string read_pipe_all(HANDLE pipe) {
	std::string data;
	std::array<char, 4096> buf {};
	DWORD read_bytes = 0;
	while (ReadFile(pipe, buf.data(), static_cast<DWORD>(buf.size()), &read_bytes, nullptr) && read_bytes > 0) {
		data.append(buf.data(), read_bytes);
	}
	return data;
}

} // namespace

ProcessResult run_process(const std::vector<std::string> &args, const std::filesystem::path &cwd) {
	ProcessResult res;
	if (args.empty()) {
		res.error = "run_process: empty command";
		return res;
	}

	SECURITY_ATTRIBUTES sa {};
	sa.nLength = sizeof(sa);
	sa.bInheritHandle = TRUE;

	HANDLE out_read = nullptr;
	HANDLE out_write = nullptr;
	HANDLE err_read = nullptr;
	HANDLE err_write = nullptr;
	if (!CreatePipe(&out_read, &out_write, &sa, 0) || !CreatePipe(&err_read, &err_write, &sa, 0)) {
		res.error = "CreatePipe failed";
		if (out_read) CloseHandle(out_read);
		if (out_write) CloseHandle(out_write);
		if (err_read) CloseHandle(err_read);
		if (err_write) CloseHandle(err_write);
		return res;
	}
	SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);
	SetHandleInformation(err_read, HANDLE_FLAG_INHERIT, 0);

	std::string cmdline;
	for (std::size_t i = 0; i < args.size(); ++i) {
		if (i > 0) cmdline.push_back(' ');
		cmdline += quote_win_arg(args[i]);
	}

	STARTUPINFOA si {};
	si.cb = sizeof(si);
	si.dwFlags = STARTF_USESTDHANDLES;
	si.hStdOutput = out_write;
	si.hStdError = err_write;
	si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

	PROCESS_INFORMATION pi {};
	std::string cwd_str = cwd.string();
	const BOOL created = CreateProcessA(nullptr,
	                                    cmdline.data(),
	                                    nullptr,
	                                    nullptr,
	                                    TRUE,
	                                    0,
	                                    nullptr,
	                                    cwd.empty() ? nullptr : cwd_str.c_str(),
	                                    &si,
	                                    &pi);
	CloseHandle(out_write);
	CloseHandle(err_write);

	if (!created) {
		res.error = "CreateProcessA failed for '" + args[0] + "'";
		CloseHandle(out_read);
		CloseHandle(err_read);
		return res;
	}

	res.stdout_text = read_pipe_all(out_read);
	res.stderr_text = read_pipe_all(err_read);
	CloseHandle(out_read);
	CloseHandle(err_read);

	WaitForSingleObject(pi.hProcess, INFINITE);
	DWORD exit_code = 1;
	GetExitCodeProcess(pi.hProcess, &exit_code);
	res.exit_code = static_cast<int>(exit_code);
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return res;
}

#else

namespace {

void close_fd(int &fd) {
	if (fd >= 0) {
		::close(fd);
		fd = -1;
	}
}

void set_nonblocking(int fd) {
	const int flags = ::fcntl(fd, F_GETFL, 0);
	if (flags >= 0) {
		::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
	}
}

} // namespace

ProcessResult run_process(const std::vector<std::string> &args, const std::filesystem::path &cwd) {
	ProcessResult res;
	if (args.empty()) {
		res.error = "run_process: empty command";
		return res;
	}

	int out_pipe[2] = {-1, -1};
	int err_pipe[2] = {-1, -1};
	if (::pipe(out_pipe) != 0) {
		res.error = std::string("pipe() failed: ") + std::strerror(errno);
		return res;
	}
	if (::pipe(err_pipe) != 0) {
		res.error = std::string("pipe() failed: ") + std::strerror(errno);
		close_fd(out_pipe[0]);
		close_fd(out_pipe[1]);
		return res;
	}

	const pid_t pid = ::fork();
	if (pid < 0) {
		res.error = std::string("fork() failed: ") + std::strerror(errno);
		close_fd(out_pipe[0]);
		close_fd(out_pipe[1]);
		close_fd(err_pipe[0]);
		close_fd(err_pipe[1]);
		return res;
	}

	if (pid == 0) {
		::dup2(out_pipe[1], STDOUT_FILENO);
		::dup2(err_pipe[1], STDERR_FILENO);
		close_fd(out_pipe[0]);
		close_fd(out_pipe[1]);
		close_fd(err_pipe[0]);
		close_fd(err_pipe[1]);

		if (!cwd.empty()) {
			if (::chdir(cwd.c_str()) != 0) {
				const char *msg = "macroduck: chdir failed\n";
				const ssize_t ignored = ::write(STDERR_FILENO, msg, std::strlen(msg));
				(void)ignored;
				::_exit(127);
			}
		}

		std::vector<char *> argv;
		argv.reserve(args.size() + 1);
		for (const auto &arg : args) {
			argv.push_back(const_cast<char *>(arg.c_str()));
		}
		argv.push_back(nullptr);

		::execvp(argv[0], argv.data());
		const char *err = std::strerror(errno);
		const ssize_t ignored1 = ::write(STDERR_FILENO, argv[0], std::strlen(argv[0]));
		const ssize_t ignored2 = ::write(STDERR_FILENO, ": ", 2);
		const ssize_t ignored3 = ::write(STDERR_FILENO, err, std::strlen(err));
		const ssize_t ignored4 = ::write(STDERR_FILENO, "\n", 1);
		(void)ignored1;
		(void)ignored2;
		(void)ignored3;
		(void)ignored4;
		::_exit(127);
	}

	close_fd(out_pipe[1]);
	close_fd(err_pipe[1]);
	set_nonblocking(out_pipe[0]);
	set_nonblocking(err_pipe[0]);

	std::array<char, 4096> buf {};
	while (out_pipe[0] >= 0 || err_pipe[0] >= 0) {
		struct pollfd fds[2];
		nfds_t nfds = 0;
		int out_idx = -1;
		int err_idx = -1;
		if (out_pipe[0] >= 0) {
			out_idx = static_cast<int>(nfds);
			fds[nfds++] = {out_pipe[0], POLLIN, 0};
		}
		if (err_pipe[0] >= 0) {
			err_idx = static_cast<int>(nfds);
			fds[nfds++] = {err_pipe[0], POLLIN, 0};
		}

		const int pr = ::poll(fds, nfds, -1);
		if (pr < 0) {
			if (errno == EINTR) {
				continue;
			}
			break;
		}

		auto drain = [&](int &fd, std::string &target) {
			for (;;) {
				const ssize_t n = ::read(fd, buf.data(), buf.size());
				if (n > 0) {
					target.append(buf.data(), static_cast<std::size_t>(n));
				} else if (n == 0) {
					close_fd(fd);
					break;
				} else if (errno == EAGAIN || errno == EWOULDBLOCK) {
					break;
				} else if (errno == EINTR) {
					continue;
				} else {
					close_fd(fd);
					break;
				}
			}
		};

		if (out_idx >= 0 && (fds[out_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
			drain(out_pipe[0], res.stdout_text);
		}
		if (err_idx >= 0 && (fds[err_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
			drain(err_pipe[0], res.stderr_text);
		}
	}

	close_fd(out_pipe[0]);
	close_fd(err_pipe[0]);

	int status = 0;
	while (::waitpid(pid, &status, 0) < 0) {
		if (errno != EINTR) {
			res.error = std::string("waitpid() failed: ") + std::strerror(errno);
			return res;
		}
	}
	if (WIFEXITED(status)) {
		res.exit_code = WEXITSTATUS(status);
	} else if (WIFSIGNALED(status)) {
		res.exit_code = 128 + WTERMSIG(status);
	} else {
		res.exit_code = -1;
	}
	return res;
}

#endif

} // namespace macroduck::cli
