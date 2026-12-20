#include <cstring> // strcpy
#include "function.h"
#include <algorithm>

/**************************************************************/
/******************** Function class **************************/
//--------------------------------------------------------------
Function::Function()
{
	definitionPane = definitionLine = -1;
	callingStep = initCallingStep = 1;
	stepIncrement = 0;
	stepCounter = 0;
	sequencerStep = 0;
	repetitionCounter = 0;
	numRepeatTimesSet = false;
	boundInstNdx = -1;
	numArgs = 0;
	nameError = false;
	argErrorType = 0;
	onUnbindFuncNdx = -1;
	onUnbindSet = false;
}

//--------------------------------------------------------------
void Function::appendLine(const std::string& line, int offset)
{
	if (!body.empty()) body += '\n';
	body += line;
	lineOffsets.push_back(offset);
}

//--------------------------------------------------------------
std::string Function::printStr()
{
	return body;
}

//--------------------------------------------------------------
void Function::setIndex(int index)
{
	funcNdx = index;
}

//--------------------------------------------------------------
int Function::getIndex()
{
	return funcNdx;
}

//--------------------------------------------------------------
void Function::setName(std::string funcName)
{
	if (funcName.size() > 50) {
		nameError = true;
		return;
	}
	nameError = false;
	strcpy(name, funcName.c_str());
}

//--------------------------------------------------------------
std::string Function::getName()
{
	std::string str(name);
	return str;
}

//--------------------------------------------------------------
bool Function::getNameError()
{
	return nameError;
}

//--------------------------------------------------------------
void Function::setArgument(std::string str)
{
	// up to 50 arguments, in arguments[0] to arguments[49], so the 51st is an error, and not written after them
	if (numArgs >= 50) {
		argErrorType = 1;
		return;
	}
	if (str.size() > 20) {
		argErrorType = 2;
		return;
	}
	argErrorType = 0;
	strcpy(arguments[numArgs++], str.c_str());
}

//--------------------------------------------------------------
void Function::resetArgumentIndex()
{
	numArgs = 0;
}

//--------------------------------------------------------------
int Function::getNumArgs()
{
	return numArgs;
}

//--------------------------------------------------------------
std::string Function::getArgument(int ndx)
{
	if (ndx < 0 || ndx >= 50) return "";
	std::string str(arguments[ndx]);
	return str;
}

//--------------------------------------------------------------
int Function::getArgError()
{
	return argErrorType;
}

//--------------------------------------------------------------
void Function::setBind(int boundInstindex, int callStep, int stepIncr, int numTimes, int startAt)
{
	// the events are counted from the bind (see countEvent())
	startAtEvent = startAt;
	eventCounter = 0;
	boundInstNdx = boundInstindex;
	// - 1 because LiveLily is 1-based, but C++ is 0-based
	callingStep = callStep - 1;
	initCallingStep = callingStep;
	stepIncrement = stepIncr;
	// the calls of times are counted from this bind, also when the function is bound again before it is released
	numRepeatTimes = numTimes;
	numRepeatTimesSet = (numRepeatTimes > 0);
	repetitionCounter = 0;
}

//--------------------------------------------------------------
bool Function::countEvent()
{
	// e.g. with startat 3 every 3, the function is called at the third event after the bind, and then at every third one
	eventCounter++;
	int sinceStart = eventCounter - startAtEvent;
	if (sinceStart < 0) return false;
	return sinceStart % std::max(1, stepIncrement) == 0;
}

//--------------------------------------------------------------
int Function::releaseBind()
{
	boundInstNdx = -1;
	stepIncrement = 0;
	stepCounter = 0;
	repetitionCounter = 0;
	numRepeatTimesSet = false;
	if (onUnbindSet) return onUnbindFuncNdx;
	else return -1;
}

//--------------------------------------------------------------
void Function::onUnbindFunc(int funcNdx)
{
	onUnbindFuncNdx = funcNdx;
	onUnbindSet = true;
}

//--------------------------------------------------------------
int Function::getBoundInst()
{
	return boundInstNdx;
}

//--------------------------------------------------------------
int Function::getCallingStep()
{
	return callingStep;
}

//--------------------------------------------------------------
void Function::addStepIncrement()
{
	callingStep += stepIncrement;
}

//--------------------------------------------------------------
void Function::resetCallingStep()
{
	// at the start of a bar, by the steps of the bar that ended (a step further than a bar is in a later bar)
	// a calling step within the bar (e.g. a step set with bind, without every) stays, so the function is called at it in every bar
	if (sequencerStep > 0 && callingStep >= sequencerStep) callingStep -= sequencerStep;
}

//--------------------------------------------------------------
int Function::incrementCallCounter()
{
	int releaseBindFuncNdx = -1;
	if (numRepeatTimesSet) {
		repetitionCounter++;
		if (repetitionCounter == numRepeatTimes) {
			releaseBindFuncNdx = releaseBind();
		}
	}
	return releaseBindFuncNdx;
}

//--------------------------------------------------------------
void Function::setStepCounter(int num)
{
	// gets the sequence steps of the bound instrument
	stepCounter = num;
}

//--------------------------------------------------------------
void Function::clear()
{
	body.clear();
	lineOffsets.clear();
}

//--------------------------------------------------------------
void Function::setDefinitionLocation(int pane, int line)
{
	definitionPane = pane;
	definitionLine = line;
}

//--------------------------------------------------------------
int Function::getDefinitionPane()
{
	return definitionPane;
}

//--------------------------------------------------------------
int Function::getDefinitionLine()
{
	return definitionLine;
}
