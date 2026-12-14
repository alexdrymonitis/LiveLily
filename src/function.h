#ifndef FUNCTION_H
#define FUNCTION_H

#include <string>
#include <vector>

// class for storing data concerning livelily functions
class Function
{
	public:
		Function();
		// offset is the line of the editor the body line is in, counted from the line of \function (see Session::isFunction())
		void appendLine(const std::string& line, int offset);
		const std::vector<int>& getLineOffsets() const { return lineOffsets; }
		std::string printStr();
		void setIndex(int index);
		int getIndex();
		void setName(std::string funcName);
		std::string getName();
		bool getNameError();
		void setArgument(std::string str);
		void resetArgumentIndex();
		int getNumArgs();
		std::string getArgument(int ndx);
		int getArgError();
		// startAt is the event (e.g. the bar of barstart) of the first call, from 1, for the binds that are not to an instrument (see countEvent())
		void setBind(int boundInstindex, int callStep, int stepIncr, int numTimes, int startAt = 1);
		// counts an event a function that is not bound to an instrument is bound to (e.g. a beat), and whether it is called at it:
		// at the event of startat, and then at every stepIncrement events (every one if it is not set)
		bool countEvent();
		int releaseBind();
		void onUnbindFunc(int funcNdx);
		int getBoundInst();
		// changes the instrument (or other target) a function is bound to, when instruments are added or removed (-1 unbinds it)
		void setBoundInst(int ndx) { boundInstNdx = ndx; }
		int getCallingStep();
		// a function bound to an instrument is called at a note of the bar, and then every stepIncrement notes (see setBind())
		// (its steps are the notes of the instrument, without its rests and the notes tied from the notes before them)
		// the steps go on into the next bar: the bar's number of notes is set at every step (setBarSteps()), and at the start of
		// the next bar, the calling step goes back by that number (resetCallingStep()), so that every 6 in bars of 4 notes
		// calls at the notes 1 and 7, which is 3 of the second bar, and a bar without notes doesn't count
		void addStepIncrement();
		void setBarSteps(int steps) { sequencerStep = steps; }
		void resetCallingStep();
		int incrementCallCounter();
		void setStepCounter(int num);
		void clear();
		// the pane and line where the function was defined, used to show errors of bound functions on that line
		void setDefinitionLocation(int pane, int line);
		int getDefinitionPane();
		int getDefinitionLine();
	private:
		int funcNdx;
		int definitionPane;
		int definitionLine;
		int callingStep;
		int numRepeatTimes;
		bool numRepeatTimesSet;
		int repetitionCounter;
		int initCallingStep;
		int stepIncrement;
		int stepCounter;
		int startAtEvent = 1;
		int eventCounter = 0;
		int sequencerStep;
		int boundInstNdx;
		int numArgs;
		bool nameError;
		int argErrorType;
		int onUnbindFuncNdx;
		bool onUnbindSet;
		// overhead for not needing to allocate memory durint runtime
		// up to 50 arguments and up to 20 chars for each arg (+1 for num terminating char)
		char arguments[50][21];
		char name[51]; // again overhead
		// the function body, with its lines separated by newline characters
		std::string body;
		std::vector<int> lineOffsets;
};

#endif
