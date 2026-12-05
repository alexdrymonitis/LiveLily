#include "terminal.h"
#include "keys.h"
#include <algorithm>
#include <cctype>
#include <vector>

#ifdef LIVELILY_TERMINAL
extern "C" {
#include <vterm.h>
}
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <cstdlib>
#include <cstring>
// the attribute that attaches a process to a pseudo-console, for SDKs older than ConPTY
#ifndef PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE
#define PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE ProcThreadAttributeValue(22, FALSE, TRUE, FALSE)
#endif
#else
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <util.h>
#include <libproc.h>
#else
#include <pty.h>
#endif
extern char** environ;
#endif
#endif

#ifdef LIVELILY_TERMINAL

namespace {
// a character as UTF-8
std::string utf8(uint32_t c)
{
	std::string s;
	if (c < 0x80) s += (char)c;
	else if (c < 0x800) {
		s += (char)(0xC0 | (c >> 6));
		s += (char)(0x80 | (c & 0x3F));
	}
	else if (c < 0x10000) {
		s += (char)(0xE0 | (c >> 12));
		s += (char)(0x80 | ((c >> 6) & 0x3F));
		s += (char)(0x80 | (c & 0x3F));
	}
	else {
		s += (char)(0xF0 | (c >> 18));
		s += (char)(0x80 | ((c >> 12) & 0x3F));
		s += (char)(0x80 | ((c >> 6) & 0x3F));
		s += (char)(0x80 | (c & 0x3F));
	}
	return s;
}

#ifdef _WIN32
// ConPTY's functions, which are looked up in kernel32 (see Terminal::startProcess())
typedef HRESULT (WINAPI *CreatePseudoConsoleFn)(COORD, HANDLE, HANDLE, DWORD, void**);
typedef HRESULT (WINAPI *ResizePseudoConsoleFn)(void*, COORD);
typedef void (WINAPI *ClosePseudoConsoleFn)(void*);
void closePseudoConsole(void* console)
{
	auto close = (ClosePseudoConsoleFn)(void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "ClosePseudoConsole");
	if (close != nullptr) close(console);
}
// a string of Windows (UTF-16) as UTF-8
std::string narrow(const std::wstring& wide)
{
	if (wide.empty()) return "";
	int size = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), (int)wide.size(), nullptr, 0, nullptr, nullptr);
	std::string out((size_t)size, '\0');
	WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), (int)wide.size(), out.data(), size, nullptr, nullptr);
	return out;
}
#endif

VTermColor vtermColor(Color c)
{
	VTermColor color;
	vterm_color_rgb(&color, c.r, c.g, c.b);
	return color;
}
}

// libvterm's callbacks, which reach the private members of the terminal
struct TerminalCallbacks
{
	static void output(const char* bytes, size_t len, void* user)
	{
		static_cast<Terminal*>(user)->write(std::string(bytes, len));
	}
	static int setTermProp(VTermProp prop, VTermValue* value, void* user)
	{
		Terminal* term = static_cast<Terminal*>(user);
		if (prop == VTERM_PROP_CURSORVISIBLE) term->cursorVisible = value->boolean;
		else if (prop == VTERM_PROP_TITLE) {
			// the title can come in fragments
			if (value->string.initial) term->termTitle.clear();
			term->termTitle.append(value->string.str, value->string.len);
		}
		return 1;
	}
};

//--------------------------------------------------------------
bool Terminal::start(int numRows, int numCols, std::string& error)
{
	rows = std::max(1, numRows);
	cols = std::max(1, numCols);
	if (!startProcess(error)) return false;
	// the screen, in UTF-8, with the colors of the editor as its default colors
	vt = vterm_new(rows, cols);
	vterm_set_utf8(vt, 1);
	vterm_output_set_callback(vt, &TerminalCallbacks::output, this);
	screen = vterm_obtain_screen(vt);
	static VTermScreenCallbacks callbacks = {};
	callbacks.settermprop = &TerminalCallbacks::setTermProp;
	vterm_screen_set_callbacks(screen, &callbacks, this);
	vterm_screen_enable_altscreen(screen, 1);
	vterm_screen_reset(screen, 1);
	// the blues of the palette are lighter than xterm's, which are hard to read on the dark background of the editor
	VTermColor blue, brightBlue;
	vterm_color_rgb(&blue, 80, 120, 255);
	vterm_color_rgb(&brightBlue, 120, 160, 255);
	vterm_state_set_palette_color(vterm_obtain_state(vt), 4, &blue);
	vterm_state_set_palette_color(vterm_obtain_state(vt), 12, &brightBlue);
	reader = std::thread(&Terminal::readLoop, this);
	return true;
}

//--------------------------------------------------------------
Terminal::~Terminal()
{
	// the shell ends (and what runs in it), as when a terminal window is closed, and the thread that waits for it with it
	stopProcess();
	if (vt != nullptr) vterm_free(vt);
}

//--------------------------------------------------------------
bool Terminal::update()
{
	if (vt == nullptr) return false;
	std::string bytes;
	{
		std::lock_guard<std::mutex> lock(pendingMutex);
		bytes.swap(pending);
	}
	if (!bytes.empty()) vterm_input_write(vt, bytes.data(), bytes.size());
	// the shell may have ended while a program it started still has the pseudo-terminal open (e.g. in the background)
	// (and on Windows, the pseudo-console stays open after its shell ends)
	if (!exited && processEnded()) exited = true;
	return !bytes.empty();
}

//--------------------------------------------------------------
void Terminal::resize(int numRows, int numCols)
{
	numRows = std::max(1, numRows);
	numCols = std::max(1, numCols);
	if (vt == nullptr || (numRows == rows && numCols == cols)) return;
	rows = numRows;
	cols = numCols;
	vterm_set_size(vt, rows, cols);
	resizeProcess();
}

//--------------------------------------------------------------
void Terminal::key(int key, bool shift, bool ctrl, bool alt)
{
	if (vt == nullptr) return;
	int mod = VTERM_MOD_NONE;
	if (shift) mod |= VTERM_MOD_SHIFT;
	if (alt) mod |= VTERM_MOD_ALT;
	if (ctrl) mod |= VTERM_MOD_CTRL;
	VTermKey special = VTERM_KEY_NONE;
	switch (key) {
		case Key::enter: special = VTERM_KEY_ENTER; break;
		case Key::tab: special = VTERM_KEY_TAB; break;
		case Key::backspace: special = VTERM_KEY_BACKSPACE; break;
		case Key::escape: special = VTERM_KEY_ESCAPE; break;
		case Key::del: special = VTERM_KEY_DEL; break;
		case Key::up: special = VTERM_KEY_UP; break;
		case Key::down: special = VTERM_KEY_DOWN; break;
		case Key::left: special = VTERM_KEY_LEFT; break;
		case Key::right: special = VTERM_KEY_RIGHT; break;
		case Key::insert: special = VTERM_KEY_INS; break;
		case Key::home: special = VTERM_KEY_HOME; break;
		case Key::end: special = VTERM_KEY_END; break;
		case Key::pageUp: special = VTERM_KEY_PAGEUP; break;
		case Key::pageDown: special = VTERM_KEY_PAGEDOWN; break;
		default:
			if (key >= Key::f1 && key <= Key::f1 + 11) special = (VTermKey)VTERM_KEY_FUNCTION(key - Key::f1 + 1);
			break;
	}
	if (special != VTERM_KEY_NONE) {
		vterm_keyboard_key(vt, special, (VTermModifier)mod);
		return;
	}
	if (key < 32 || (key >= 0xe000 && key <= 0xf8ff)) return;
	// Ctrl with a letter or one of @[\]^_ is its control character (e.g. Ctrl+C is 3), as terminals send it, also with Shift
	// (libvterm would send other forms for some of them, which shells don't read)
	if (ctrl) {
		int c = (key < 128 ? std::tolower(key) : key);
		if ((c >= 'a' && c <= 'z') || c == '@' || c == '[' || c == '\\' || c == ']' || c == '^' || c == '_' || c == ' ') {
			std::string bytes;
			if (alt) bytes += '\x1b';
			bytes += (char)(c == ' ' ? 0 : (c & 0x1f));
			write(bytes);
			return;
		}
	}
	vterm_keyboard_unichar(vt, (uint32_t)key, (VTermModifier)(mod & ~VTERM_MOD_CTRL));
}

//--------------------------------------------------------------
std::string Terminal::title() const
{
	return (termTitle.empty() ? shellName : termTitle);
}

//--------------------------------------------------------------
void Terminal::fill(CellGrid& grid, Color foreground, Color background, bool takingKeys)
{
	if (screen == nullptr) return;
	VTermColor defaultFg = vtermColor(foreground);
	VTermColor defaultBg = vtermColor(background);
	vterm_screen_set_default_colors(screen, &defaultFg, &defaultBg);
	auto toColor = [&](VTermColor c) {
		vterm_screen_convert_color_to_rgb(screen, &c);
		return Color{c.rgb.red, c.rgb.green, c.rgb.blue};
	};
	int numRows = std::min(rows, grid.rows);
	int numCols = std::min(cols, grid.cols);
	for (int r = 0; r < numRows; r++) {
		// the backgrounds that aren't the default one, in runs of cells with the same color
		int runStart = -1;
		Color runColor{};
		auto endRun = [&](int end) {
			if (runStart < 0) return;
			GridRect rect;
			rect.row = r;
			rect.col = runStart;
			rect.numCols = end - runStart;
			rect.color = runColor;
			grid.backgrounds.push_back(rect);
			runStart = -1;
		};
		for (int c = 0; c < numCols; c++) {
			VTermScreenCell cell;
			vterm_screen_get_cell(screen, VTermPos{r, c}, &cell);
			bool defaultFgCell = VTERM_COLOR_IS_DEFAULT_FG(&cell.fg);
			bool defaultBgCell = VTERM_COLOR_IS_DEFAULT_BG(&cell.bg);
			Color fg = (defaultFgCell ? foreground : toColor(cell.fg));
			Color bg = (defaultBgCell ? background : toColor(cell.bg));
			bool hasBg = !defaultBgCell;
			// reverse video swaps the colors, so the cell has a background in the color of the text
			if (cell.attrs.reverse) {
				std::swap(fg, bg);
				hasBg = true;
			}
			if (hasBg) {
				if (runStart >= 0 && !(bg == runColor)) endRun(c);
				if (runStart < 0) {
					runStart = c;
					runColor = bg;
				}
			}
			else {
				endRun(c);
			}
			// the second cell of a wide character is empty
			if (cell.chars[0] == 0 || cell.chars[0] == (uint32_t)-1) continue;
			std::string ch;
			for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && cell.chars[i] != 0; i++) ch += utf8(cell.chars[i]);
			GridCell& gridCell = grid.at(r, c);
			gridCell.ch = ch;
			gridCell.color = fg;
		}
		endRun(numCols);
	}
	// the cursor, drawn after the text, with the character under it in the color of the background on a block
	VTermPos pos;
	vterm_state_get_cursorpos(vterm_obtain_state(vt), &pos);
	if (cursorVisible || !takingKeys) {
		GridCursor& cursor = grid.cursor;
		cursor.shape = (takingKeys ? GridCursor::Shape::block : GridCursor::Shape::outline);
		cursor.row = std::clamp(pos.row, 0, std::max(0, numRows - 1));
		cursor.col = std::clamp(pos.col, 0, std::max(0, numCols - 1));
		cursor.color = foreground;
		cursor.inRow = false;
		if (takingKeys && grid.contains(cursor.row, cursor.col)) {
			cursor.charOnTop = grid.at(cursor.row, cursor.col).ch;
			cursor.charColor = background;
		}
	}
}

#ifdef _WIN32

//--------------------------------------------------------------
bool Terminal::startProcess(std::string& error)
{
	// ConPTY is looked up when it is needed, so that LiveLily also runs on versions of Windows without it
	HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
	auto create = (CreatePseudoConsoleFn)(void*)GetProcAddress(kernel, "CreatePseudoConsole");
	if (create == nullptr || GetProcAddress(kernel, "ResizePseudoConsole") == nullptr || GetProcAddress(kernel, "ClosePseudoConsole") == nullptr) {
		error = "the terminal needs Windows 10 (version 1809) or later";
		return false;
	}
	// the shell of the user (cmd.exe, unless COMSPEC names another one)
	const wchar_t* comspec = _wgetenv(L"COMSPEC");
	std::wstring shell = (comspec != nullptr && comspec[0] != L'\0' ? comspec : L"cmd.exe");
	std::string shellPath = narrow(shell);
	shellName = shellPath.substr(shellPath.find_last_of("\\/") + 1);
	// the pipes to and from the pseudo-console, whose other ends the pseudo-console keeps
	HANDLE inRead = nullptr, inWrite = nullptr, outRead = nullptr, outWrite = nullptr;
	if (!CreatePipe(&inRead, &inWrite, nullptr, 0) || !CreatePipe(&outRead, &outWrite, nullptr, 0)) {
		error = "could not start a terminal: no pipes for it";
		for (HANDLE h : {inRead, inWrite, outRead, outWrite}) if (h != nullptr) CloseHandle(h);
		return false;
	}
	COORD size = {(SHORT)cols, (SHORT)rows};
	void* console = nullptr;
	HRESULT result = create(size, inRead, outWrite, 0, &console);
	CloseHandle(inRead);
	CloseHandle(outWrite);
	if (FAILED(result)) {
		error = "could not start a terminal: no pseudo-console";
		CloseHandle(inWrite);
		CloseHandle(outRead);
		return false;
	}
	// the shell is attached to the pseudo-console, and gets none of LiveLily's handles
	// (its standard handles are invalid, so that it doesn't get LiveLily's if they are redirected, and uses the pseudo-console)
	STARTUPINFOEXW info;
	ZeroMemory(&info, sizeof(info));
	info.StartupInfo.cb = sizeof(STARTUPINFOEXW);
	info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
	info.StartupInfo.hStdInput = INVALID_HANDLE_VALUE;
	info.StartupInfo.hStdOutput = INVALID_HANDLE_VALUE;
	info.StartupInfo.hStdError = INVALID_HANDLE_VALUE;
	SIZE_T attributesSize = 0;
	InitializeProcThreadAttributeList(nullptr, 1, 0, &attributesSize);
	std::vector<char> attributes(attributesSize);
	info.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)attributes.data();
	bool attached = InitializeProcThreadAttributeList(info.lpAttributeList, 1, 0, &attributesSize) &&
			UpdateProcThreadAttribute(info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, console, sizeof(console), nullptr, nullptr);
	PROCESS_INFORMATION processInfo;
	ZeroMemory(&processInfo, sizeof(processInfo));
	std::wstring commandLine = L"\"" + shell + L"\"";
	bool started = attached && CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, FALSE, EXTENDED_STARTUPINFO_PRESENT,
			nullptr, nullptr, &info.StartupInfo, &processInfo);
	if (attached) DeleteProcThreadAttributeList(info.lpAttributeList);
	if (!started) {
		error = "could not start " + shellName + " in a terminal";
		closePseudoConsole(console);
		CloseHandle(inWrite);
		CloseHandle(outRead);
		return false;
	}
	CloseHandle(processInfo.hThread);
	pseudoConsole = console;
	inputWrite = inWrite;
	outputRead = outRead;
	process = processInfo.hProcess;
	processId = processInfo.dwProcessId;
	return true;
}

//--------------------------------------------------------------
void Terminal::stopProcess()
{
	if (pseudoConsole == nullptr) return;
	// closing the pseudo-console ends the shell, and the pipe from it, which ends the thread that reads it
	// (the thread reads what is left while it closes, as closing waits for that on some versions of Windows)
	stopReading = true;
	closePseudoConsole(pseudoConsole);
	pseudoConsole = nullptr;
	if (reader.joinable()) {
#if defined(_MSC_VER)
		// on versions of Windows where closing the pseudo-console leaves the pipe open, the read the thread waits in is cancelled
		for (int i = 0; i < 200 && !readerDone; i++) {
			CancelSynchronousIo((HANDLE)reader.native_handle());
			Sleep(5);
		}
#endif
		reader.join();
	}
	if (process != nullptr) {
		if (WaitForSingleObject((HANDLE)process, 100) != WAIT_OBJECT_0) TerminateProcess((HANDLE)process, 1);
		CloseHandle((HANDLE)process);
		process = nullptr;
	}
	if (inputWrite != nullptr) CloseHandle((HANDLE)inputWrite);
	if (outputRead != nullptr) CloseHandle((HANDLE)outputRead);
	inputWrite = outputRead = nullptr;
}

//--------------------------------------------------------------
void Terminal::readLoop()
{
	char buffer[8192];
	while (!stopReading) {
		DWORD n = 0;
		if (!ReadFile((HANDLE)outputRead, buffer, sizeof(buffer), &n, nullptr) || n == 0) {
			// the pipe is closed (the pseudo-console is closed), or the read was cancelled (see stopProcess())
			exited = true;
			break;
		}
		std::lock_guard<std::mutex> lock(pendingMutex);
		pending.append(buffer, (size_t)n);
	}
	readerDone = true;
}

//--------------------------------------------------------------
bool Terminal::processEnded()
{
	return (process != nullptr && WaitForSingleObject((HANDLE)process, 0) == WAIT_OBJECT_0);
}

//--------------------------------------------------------------
void Terminal::resizeProcess()
{
	if (pseudoConsole == nullptr) return;
	auto resize = (ResizePseudoConsoleFn)(void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "ResizePseudoConsole");
	COORD size = {(SHORT)cols, (SHORT)rows};
	if (resize != nullptr) resize(pseudoConsole, size);
}

//--------------------------------------------------------------
void Terminal::write(const std::string& bytes)
{
	if (inputWrite == nullptr || exited) return;
	size_t done = 0;
	while (done < bytes.size()) {
		DWORD n = 0;
		if (!WriteFile((HANDLE)inputWrite, bytes.data() + done, (DWORD)(bytes.size() - done), &n, nullptr)) return;
		done += n;
	}
}

//--------------------------------------------------------------
std::string Terminal::runningProgram() const
{
	if (process == nullptr || exited) return "";
	// a program the shell has started, which is a process whose parent is the shell
	std::string name;
	HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snapshot == INVALID_HANDLE_VALUE) return "";
	PROCESSENTRY32W entry;
	entry.dwSize = sizeof(entry);
	for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
		if (entry.th32ParentProcessID != processId) continue;
		std::string exe = narrow(entry.szExeFile);
		if (_stricmp(exe.c_str(), "conhost.exe") == 0) continue;
		name = exe;
		break;
	}
	CloseHandle(snapshot);
	return name;
}

#else

//--------------------------------------------------------------
bool Terminal::startProcess(std::string& error)
{
	const char* shellEnv = std::getenv("SHELL");
	std::string shellPath = (shellEnv != nullptr && shellEnv[0] != '\0' ? shellEnv : "/bin/sh");
	shellName = shellPath.substr(shellPath.find_last_of('/') + 1);
	// everything the new process needs is made before fork(), as after it only async-signal-safe calls can be made until exec
	// (LiveLily has other threads, e.g. audio and Python), with TERM set for the terminal libvterm emulates
	std::vector<std::string> envStrings;
	for (char** env = environ; env != nullptr && *env != nullptr; env++) {
		if (std::strncmp(*env, "TERM=", 5) != 0 && std::strncmp(*env, "COLUMNS=", 8) != 0 && std::strncmp(*env, "LINES=", 6) != 0) envStrings.push_back(*env);
	}
	envStrings.push_back("TERM=xterm-256color");
	std::vector<char*> envp;
	for (std::string& s : envStrings) envp.push_back(s.data());
	envp.push_back(nullptr);
	// the shell is interactive, and not a login shell, as in a new terminal window of most systems
	std::string arg0 = shellPath;
	char* argv[] = {arg0.data(), nullptr};
	long maxFd = sysconf(_SC_OPEN_MAX);
	if (maxFd < 0 || maxFd > 65536) maxFd = 65536;
	struct winsize size;
	std::memset(&size, 0, sizeof(size));
	size.ws_row = (unsigned short)rows;
	size.ws_col = (unsigned short)cols;
	int fd = -1;
	pid_t pid = forkpty(&fd, nullptr, nullptr, &size);
	if (pid < 0) {
		error = std::string("could not start a terminal: ") + std::strerror(errno);
		return false;
	}
	if (pid == 0) {
		// the shell doesn't get LiveLily's open files (sockets, the audio device), nor the signals LiveLily ignores or blocks
		for (int f = 3; f < (int)maxFd; f++) close(f);
		struct sigaction action;
		std::memset(&action, 0, sizeof(action));
		action.sa_handler = SIG_DFL;
		for (int sig : {SIGPIPE, SIGINT, SIGQUIT, SIGTERM, SIGHUP, SIGCHLD, SIGTSTP, SIGTTIN, SIGTTOU, SIGWINCH}) sigaction(sig, &action, nullptr);
		sigset_t none;
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, nullptr);
		execve(shellPath.c_str(), argv, envp.data());
		_exit(127);
	}
	masterFd = fd;
	childPid = pid;
	fcntl(masterFd, F_SETFD, FD_CLOEXEC);
	return true;
}

//--------------------------------------------------------------
void Terminal::stopProcess()
{
	// the shell is hung up, which ends it and what runs in it
	if (childPid > 0 && !exited) kill(childPid, SIGHUP);
	stopReading = true;
	if (reader.joinable()) reader.join();
	if (masterFd >= 0) close(masterFd);
	masterFd = -1;
	if (childPid > 0) {
		// the process is waited for, so that it doesn't stay a zombie, and killed if it doesn't end after the hang up
		int status;
		bool ended = false;
		for (int i = 0; i < 20 && !ended; i++) {
			if (waitpid(childPid, &status, WNOHANG) != 0) ended = true;
			else usleep(5000);
		}
		if (!ended) {
			kill(childPid, SIGKILL);
			waitpid(childPid, &status, 0);
		}
		childPid = -1;
	}
}

//--------------------------------------------------------------
void Terminal::readLoop()
{
	char buffer[8192];
	while (!stopReading) {
		struct pollfd p = {masterFd, POLLIN, 0};
		int ready = poll(&p, 1, 50);
		if (ready < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (ready == 0) continue;
		ssize_t n = read(masterFd, buffer, sizeof(buffer));
		if (n > 0) {
			std::lock_guard<std::mutex> lock(pendingMutex);
			pending.append(buffer, (size_t)n);
		}
		else if (n < 0 && (errno == EINTR || errno == EAGAIN)) {
			continue;
		}
		else {
			// the other side of the pseudo-terminal is closed: the shell has ended (Linux gives EIO, macOS 0)
			exited = true;
			break;
		}
	}
	readerDone = true;
}

//--------------------------------------------------------------
bool Terminal::processEnded()
{
	if (childPid <= 0) return false;
	int status;
	if (waitpid(childPid, &status, WNOHANG) != childPid) return false;
	childPid = -1;
	return true;
}

//--------------------------------------------------------------
void Terminal::resizeProcess()
{
	struct winsize size;
	std::memset(&size, 0, sizeof(size));
	size.ws_row = (unsigned short)rows;
	size.ws_col = (unsigned short)cols;
	ioctl(masterFd, TIOCSWINSZ, &size);
}

//--------------------------------------------------------------
void Terminal::write(const std::string& bytes)
{
	if (masterFd < 0 || exited) return;
	size_t done = 0;
	while (done < bytes.size()) {
		ssize_t n = ::write(masterFd, bytes.data() + done, bytes.size() - done);
		if (n < 0) {
			if (errno == EINTR) continue;
			if (errno == EAGAIN) {
				usleep(1000);
				continue;
			}
			return;
		}
		done += (size_t)n;
	}
}

//--------------------------------------------------------------
std::string Terminal::runningProgram() const
{
	if (masterFd < 0 || exited || childPid <= 0) return "";
	// the process group in the foreground of the terminal, which is the shell's own while the shell waits for a command
	pid_t group = tcgetpgrp(masterFd);
	if (group <= 0 || group == childPid) return "";
	std::string name;
#if defined(__APPLE__)
	char path[PROC_PIDPATHINFO_MAXSIZE];
	if (proc_pidpath(group, path, sizeof(path)) > 0) name = path;
#else
	char path[4096];
	ssize_t n = readlink(("/proc/" + std::to_string(group) + "/exe").c_str(), path, sizeof(path) - 1);
	if (n > 0) {
		path[n] = '\0';
		name = path;
	}
#endif
	if (name.empty()) return "a program";
	return name.substr(name.find_last_of('/') + 1);
}

#endif

#else

// built without libvterm, a terminal can't start

//--------------------------------------------------------------
bool Terminal::start(int, int, std::string& error)
{
	error = "the terminal is not available on this system yet";
	return false;
}
Terminal::~Terminal() {}
bool Terminal::startProcess(std::string&) { return false; }
void Terminal::readLoop() {}
bool Terminal::processEnded() { return false; }
void Terminal::resizeProcess() {}
void Terminal::stopProcess() {}
bool Terminal::update() { return false; }
void Terminal::resize(int, int) {}
void Terminal::write(const std::string&) {}
void Terminal::key(int, bool, bool, bool) {}
std::string Terminal::runningProgram() const { return ""; }
std::string Terminal::title() const { return ""; }
void Terminal::fill(CellGrid&, Color, Color, bool) {}

#endif
