#ifndef __pyoclass_h_
#define __pyoclass_h_

#include <string>
#include <vector>
#include <atomic>
#include "m_pyo.h"

typedef int callPtr(void *);

class Pyo {
	public:
		//Pyo();
		~Pyo();
		void setup(int inChannels, int outChannels, int bufferSize, int sampleRate);
		void process(float *buffer);
		void fillin(float *buffer);
		void clear();
		int loadfile(const char *file, int add);
		int exec(const char *msg);
		int exec_main(const char *msg);
		int value(const char *name, float value);
		int value(const char *name, float *value, int len);
		int set(const char *name, float value);
		int set(const char *name, float *value, int len);
		void setDebug(int debugVal);
		std::vector<std::string> getStdout();
		// what Python printed (see getStdout()), as the text to type into panes (prints that start with "livelily: " or
		// "livelily-N: "), in order, with the index of their pane, and the rest, the plain output
		struct Output {
			std::vector<std::pair<int, std::string>> typed;
			std::string plain;
		};
		static Output routeStdout(const std::vector<std::string>& entries, int currentPane);
		std::string getErrorMsg();
		bool isProcessing();
		// whether the interpreter has been created (see setup())
		bool isSetup() const { return interpreter != nullptr; }
		// the inputs of the server after those of the audio input, which the SoundFonts that go through stacks are rendered into
		// (see \instname.stack), a pair of inputs (left and right) for each of them, so 8 at most
		static constexpr int soundFontInputs = 16;
		// the input buffer of the server (interleaved, inputChannels() channels), the first input of the SoundFonts in it
		// and the number of its channels, the inputs of the audio input and the inputs of the SoundFonts
		double* inputBuffer() { return pyoInBuffer; }
		int soundFontInput() const { return inChannels; }
		int inputChannels() const { return inChannels + soundFontInputs; }
		// for the autocompletion of Python panes (see Workspace::refreshPythonTable())
		// the number of executions of code (exec(), exec_main(), and loadfile(), from any thread), so that what is known of the interpreter
		// is asked again only after code that might have changed it has been executed
		unsigned getExecutions() const { return executions.load(); }
		// the names of __main__ and the builtins, one per line
		std::string globalNames();
		// the attributes of the object of a dotted name (e.g. np or np.random), one per line, which is looked up without running any code of it
		std::string names(const std::string& dotted);
		// the parameters of the callable of a dotted name (e.g. Sine), one per line, as name=default or name, without self, *args, and **kwargs
		std::string signature(const std::string& dotted);
		// the help that help(name) stored when code was executed (see Editor::loadHelpText()), as the name and its help text
		// in the first line and the lines after it, or an empty string, which is taken only once
		std::string takeHelp();
		// the value of a Python expression as a string (e.g. a call to a function defined with exec()), or an empty string
		std::string eval(const std::string& expression);

	private:
		//PyGILState_STATE gstate; // to acquire and release the Global Interpreter Lock (GIL)
		int inChannels;
		int outChannels;
		int bufferSize;
		int sampleRate;
		int debug;
		// null until setup() is called, which happens only when Python is used (e.g. with \python)
		// so that the destructor ends the interpreter only if it has been created
		PyThreadState *interpreter = nullptr;
		// whether the helper functions of autocompletion are defined in the interpreter (see names() and signature())
		bool helpersDefined = false;
		std::atomic<unsigned> executions{0};
		// the server is pyo64 (see pyo_new_interpreter() in m_pyo.h), whose input buffer has doubles, and its output buffer floats
		double *pyoInBuffer = nullptr;
		float *pyoOutBuffer = nullptr;
		callPtr *pyoCallback = nullptr;
		void *pyoId = nullptr;
		bool processing = false;
		char pyoMsg[262144];
};

#endif
