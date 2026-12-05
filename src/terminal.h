#ifndef TERMINAL_H
#define TERMINAL_H

// a terminal in a pane (:vert term, :horz term): the shell of the user in a pseudo-terminal, with its screen kept by libvterm
// (forkpty() on Linux and macOS, with $SHELL, and ConPTY on Windows 10 1809 or later, with %COMSPEC%)
// the shell is a process of its own, so what runs in it (e.g. a Python script that doesn't end) doesn't hold up LiveLily
// a thread waits for what the shell writes and keeps it, and the main thread gives it to libvterm in every frame (see update())
// so libvterm is used by the main thread only; the pane draws the screen into its grid of cells (see fill())

#include "cellgrid.h"
#include "color.h"
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

struct VTerm;
struct VTermScreen;

class Terminal
{
	public:
		Terminal();
		~Terminal();
		Terminal(const Terminal&) = delete;
		Terminal& operator=(const Terminal&) = delete;

		// starts the shell of the user in the working directory of LiveLily, with a screen of rows and columns
		// returns false with an error message if it can't
		bool start(int rows, int cols, std::string& error);
		// the size of the pane changed, so the screen and the pseudo-terminal get the new size (the shell is told with SIGWINCH)
		void resize(int rows, int cols);
		int getRows() const { return rows; }
		int getCols() const { return cols; }
		// a key of LiveLily (see keys.h) typed in the pane, with the modifiers that are held, written to the shell as a terminal writes it
		void key(int key, bool shift, bool ctrl, bool alt);
		// writes bytes to the shell as they are
		void write(const std::string& bytes);
		// gives what the shell has written since the last call to libvterm, called in every frame
		// returns true if the screen may have changed
		bool update();
		// whether the shell has ended (e.g. after exit), so its pane closes
		bool hasExited() const { return exited; }
		// the name of the program that runs in the foreground of the terminal, other than the shell (e.g. python3), or an empty string
		// for asking before a pane with a running program is closed (see Workspace::requestClosePane())
		std::string runningProgram() const;
		// the title the shell or a program sets (e.g. the working directory), or the name of the shell
		std::string title() const;
		// fills the grid with what is shown (the screen, or the lines that scrolled off its top, see scroll()): the characters in their
		// colors (foreground for the default one), the backgrounds that aren't the default one, the selection of the copy mode
		// and the cursor (a block in an active pane, at the cursor of the copy mode in it, an outline otherwise)
		void fill(CellGrid& grid, Color foreground, Color background, bool active);

		// the lines that scrolled off the top of the screen (the scrollback, up to maxScrollback of them), which the view can show
		// lines is how many lines back the view goes (negative goes forward), and the view goes back to the screen with scrollToBottom()
		void scroll(int lines);
		void scrollToBottom() { scrollOffset = 0; }
		// how many lines back the view shows, 0 for the screen
		int scrolledBack() const { return scrollOffset; }
		static constexpr int maxScrollback = 5000;

		// the copy mode, when the pane takes the keys of the panes (Ctrl+\ Ctrl+N), with a cursor over the screen and the scrollback
		// which moves as in Vim (h, j, k, l, the arrows, 0, $, gg, G, Page Up and Down, Ctrl+u, d, b, f), and a selection
		// of characters (v) or of lines (V), which y copies (see normalKey())
		void enterCopyMode();
		void leaveCopyMode();
		bool inCopyMode() const { return copyMode; }
		// 0 without a selection, 1 for characters, 2 for lines
		int selectionMode() const { return selMode; }
		// what a key does in the copy mode: nothing that the pane should know (handled), copying the selection into yanked (yanked)
		// giving the keys back to the terminal (toInput, with i, a, or Return), pasting and giving them back (paste, with p)
		// or nothing at all, for the keys the pane handles as any pane (notHandled, e.g. :, Ctrl+w, or Esc without a selection)
		enum class NormalAction { notHandled, handled, yanked, toInput, paste };
		NormalAction normalKey(int key, bool ctrl, std::string& yanked);
		// the mouse in the copy mode: the cursor at a row and column of the view (a row outside it scrolls), and a selection
		// of characters that starts at the cursor (see Workspace::mousePressed())
		void copyCursorAt(int viewRow, int col);
		void startSelection();
		// writes text to the shell as pasted text: its lines end with Return, and a program that asks for it (e.g. vim)
		// gets it between the marks of bracketed paste, so that it isn't run line by line
		void paste(const std::string& text);

	private:
		// what is done differently on every system: starting the shell in a pseudo-terminal, waiting for what it writes (on a thread)
		// whether it has ended, giving the pseudo-terminal a new size, and ending it
		bool startProcess(std::string& error);
		void readLoop();
		bool processEnded();
		void resizeProcess();
		void stopProcess();
		// libvterm's callbacks: what it answers the shell (e.g. the position of the cursor), and the properties the shell sets
		friend struct TerminalCallbacks;

		VTerm* vt = nullptr;
		VTermScreen* screen = nullptr;
		int rows = 0;
		int cols = 0;
		// the pseudo-terminal and the process of the shell: on Linux and macOS, the descriptor of the master side and the process id
		// and on Windows, the handles of the pseudo-console, of the pipes to and from it, and of the process
		int masterFd = -1;
		int childPid = -1;
		void* pseudoConsole = nullptr;
		void* inputWrite = nullptr;
		void* outputRead = nullptr;
		void* process = nullptr;
		unsigned long processId = 0;
		std::string shellName;
		std::string termTitle;
		bool cursorVisible = true;
		// the shape of the cursor a program sets (e.g. a bar in the insert mode of vim): 1 block, 2 underline, 3 bar
		int cursorShape = 1;
		std::atomic<bool> exited{false};
		std::atomic<bool> stopReading{false};
		// set by the thread that waits for the shell when it ends
		std::atomic<bool> readerDone{false};
		std::thread reader;
		// what the shell wrote, kept by the reader thread until update() takes it
		std::mutex pendingMutex;
		std::string pending;
		// the scrollback (its lines are libvterm's cells, see terminal.cpp), the view, and the copy mode (see enterCopyMode())
		// the lines of the scrollback and of the screen are numbered together, from the oldest line of the scrollback
		struct Scrollback;
		std::unique_ptr<Scrollback> scrollbackLines;
		int scrollOffset = 0;
		bool copyMode = false;
		int copyRow = 0;
		int copyCol = 0;
		int anchorRow = 0;
		int anchorCol = 0;
		int selMode = 0;
		bool gPending = false;
		// the number of lines of the scrollback, and keeping the cursor of the copy mode in view
		int scrollbackSize() const;
		void followCopyCursor();
};

#endif
