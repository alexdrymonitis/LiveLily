#ifndef SESSION_H
#define SESSION_H

#include "recorder.h"
#include <cstdint>
#include <list>
#include <memory>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <set>
#include <utility>
#include <vector>
#include "color.h"
#include <atomic>
#include <chrono>
#include <mutex>
#include <filesystem>
#include "midi.h"
#include "note_detector.h"
#include "score_export.h"
#include "osc.h"
#include "serial.h"
#include "audio.h"
#include "frontend.h"
#include "codetext.h"
#include "tokens.h"
#include "utils.h"
#include "sequencer.h"
#include <string>

#define OFRECVPORT 8001
#define OFSENDPORT 1234 // for sending sequencer data to other software
#define SCOREPARTPORT 9000
#define KEYCLIENTPORT 9100
#define HOST "localhost"
#define BACKGROUND 15

// 64ths are the minimum note duration
// so we use 4 steps per this duration as a default
#define MINDUR 256
// the MIDI velocities are separated by 16 values, from ppp to fff with mp and mf included
#define MIDIVELSTEP 16
#define BEATVIZCOEFF 0.8 // coefficient to reduce maximum brightness of rectange
#define MINDB 82 // this is equivalent to 16 MIDI velocity which is set as a ppp dynamic
#define TRACEBACKDUR 2000
#define MINTRACEBACKLINES 2

#define OSCPORT 9050 // for receiving OSC messages in editors

#define WINDOW_RESIZE_GAP 50

#define INBUFFSIZE 5

#define SENDBARDATA_WAITDUR 1000 // in milliseconds
#define NOTESXOFFSETCOEF 3 // multiplication coefficient for giving offset to the notes

#define MAESTROTHRESH 100

#define GLISSGRAIN 20 // 20ms grain for glissandi

// for the piano roll
#define KEYSWIDTHCOEFF 8


// a variable of a session (\var x 5), with its value as a string
// a variable holds a value, a number or a string (stored without its quotes, and given back in quotes, see isVariable())
// and never the name of a bar, a loop, a function, or a list, which are called by their names, or through the items of a list
struct variable
{
	std::string varStr;
	bool isString = false;
};

// where a token is in the line it was read from (see Session::tokenizeLine()), so that the cause of an error is found where it is
// written, also when the same text is written more than once (see errorTarget in parser.cpp): its column and its length, and for a
// value a command has given, the place of that command (col is -1 for a token that is not from the line)
struct TokenPos
{
	int col = -1;
	int len = 0;
};

struct CmdInput
{
	std::vector<std::string> inputVec;
	std::vector<std::string> afterCmdVec;
	bool hasBrackets;
	bool isMainCmd;
	// true for a command inside a line, whose arguments have been evaluated before it runs (see Session::evaluateTokens())
	bool argsEvaluated = false;
	// true for a line written without curly brackets (outside strings), whose command takes all of it (see Session::takeLineArgs())
	// as written, before $[x] becomes \arg {x}
	bool writtenWithoutBrackets = false;
	// the places of the tokens of inputVec in the line, one for each token, or none (see TokenPos)
	std::vector<TokenPos> positions;
};

struct CmdOutput
{
	int errorCode;
	std::string errorStr;
	// for a command inside a line, its output replaces the command and its arguments, unless this is true
	// in which case the output replaces only the command, and its arguments stay in the line after it (see Session::genOutput())
	bool keepsArgs;
	std::vector<std::string> outputVec;
	// the places of the items of outputVec in the line, given by evaluateTokens() when it gets the places of its tokens (see TokenPos)
	std::vector<TokenPos> outputPos;
};

// the engine of LiveLily: the state of a session, the parser (parser.cpp, session.cpp) and the sequencer, without the user interface
// (see doc/stage1_inventory.md, step 5)
// it reaches the user interface only through FrontendHost (frontend.h), and the system only through the interfaces of the platform
// the front end (App, see app.h) holds a Session, sets its frontend (and audioCallback) when it starts, and then calls setup()
class Session
{
	public:
		Session() { sequencer.setSession(this); }
		virtual ~Session() = default;

		// the user interface, as the engine sees it (see frontend.h), which the front end sets when it starts
		FrontendHost* frontend = nullptr;
		// sets the defaults of the session and the tables of the names of its languages, once frontend is set (see session_setup.cpp)
		// foreground is the color of names that are not highlighted
		void setup(Color foreground);
		// the pane whose code runs, which the front end sets (the active pane)
		int whichPane = 0;

		// the handler of a command, from commandTable(), which parseCommand() calls by the name of the command
		using CommandHandler = CmdOutput (Session::*)(CmdInput& cmdInput, int lineNum, int numLines);
		// vector of strings of command names that should not be expanded
		/* the signatures of commands: how parseCommand() and evaluateTokens() treat their arguments
		   the language is the same for all commands: a command takes no argument, one argument after it, or more arguments in curly brackets
		   with the first one before the brackets or inside them, and methods are concatenated to commands with a dot
		   evaluating an argument replaces the commands in it by their outputs (e.g. \rand in \myloop.goto {\rand 1 4}, or a bar name, by the lines of the bar)
		   a command gets its arguments as they are written, and they are evaluated when it runs:
		   - with values, all of them are evaluated before its code runs (see parseCommand()), which is what most commands need
		     a name that has no value of its own (an instrument, a group, an OSC client or server, and \all) stands for itself
		     inside a line (see nameKinds()), so e.g. \mute \one \two gets the two names, and \mute \random {\one \two} one of them
		   - with raw, its code evaluates the ones it needs itself, with evalArgs()
		     e.g. definitions store their lines as they are written (\bar, \loop, \function), \list.traverse runs its lines later
		     and \apply reads the name of its bar and evaluates its notes
		   the command at the start of a line gets the whole line as it is written (see parseCommand()), and a command inside a line
		   gets its arguments as they are written, and they are evaluated where they are, before it runs (see evaluateTokens())
		   values is the mode of any command that is not in the tables below (e.g. the name of a variable in its definition, x = 5) */
		enum class ArgsMode { values, raw };
		// the shape of the arguments, which parseCommand() checks for the commands and methods that declare one, with one wording for all
		// (see checkArgsShape()), and passes on without their curly brackets:
		// - list: all the arguments in curly brackets, or all of them without (e.g. \violin.ugen {sineloop lowpass} or sineloop lowpass)
		// - nameThenList: a name first, outside the curly brackets, and then the rest as a list (e.g. \env foo {adsr 15 30 65 90})
		enum class ArgsShape { any, list, nameThenList };
		struct CommandSpec {
			ArgsMode args = ArgsMode::values;
			// the command takes no arguments, so it takes nothing written after it inside a line, and what follows it stays in the line after
			// its output (e.g. \print \mousex \mousey, \print \mousex 3, or a function whose body uses no arguments, \print \pick \pick, see
			// commandSpec()), and empty curly brackets after it are none (e.g. \l.len {}); a command whose arguments are optional takes them
			// as any command does, and empty curly brackets are none of them (e.g. \add {\wave.dur {} 50})
			bool takesNothing = false;
			// the command takes everything written after it, inside a line, up to the end of the line or of the curly brackets
			// it is in, or the items in the curly brackets after it (e.g. \add 1 2 3, or \var x \add \x 1, or \add {1 2})
			bool takesRest = false;
			ArgsShape shape = ArgsShape::any;
			// the command defines a name, whose first argument is the name: written without its backslash it is the name, and otherwise
			// it is one expression (e.g. a variable, or a command with its arguments) whose value is the name (e.g. \bar \n {...}, or
			// \bar \add {\n 1} {...}), while the rest of its arguments stay as they are written, though its mode is raw (see prepareArgs())
			bool evaluatesName = false;
			// its arguments are values, and a word written among them that is not a number, a string in double quotes, a name, or a
			// command (whose own arguments are its own, e.g. \random {a b}) is an error, as a string is written in quotes (e.g. \print
			// "foo bar"); values that names and commands give are taken as they are (see checkQuotedStrings())
			bool quotedStrings = false;
		};
		// the arguments of a command or a method that declares a shape checked, and without the curly brackets around them, or an error
		CmdOutput checkArgsShape(CmdInput& cmdInput, ArgsShape shape);
		// a command of LiveLily: its handler (see the cmd...() functions), its signature, and whether it also takes methods (e.g. \insts.init)
		// all the commands are in commandTable() in parser.cpp, which is the only place a command is registered
		struct CommandEntry {
			CommandHandler handler;
			CommandSpec spec;
			bool takesMethods = false;
		};
		static const std::unordered_map<std::string, CommandEntry>& commandTable();
		// the words commands take in their curly brackets in melodic lines (e.g. wrap of \apply), which the editor completes there, as
		// other words of a melodic line are notes (see Editor's completion)
		static const std::map<std::string, std::vector<std::string>>& melodicKeywords();
		// the names defined in a session, whose methods have signatures of their own
		enum class NameKind { none, loop, list, function, variable, instrument, oscClient, oscServer, group, ugen, envelope, table, mapping };
		// a kind of name defined in a session, in one place (see nameKinds() in parser.cpp), which a new kind is added to:
		// - article: the kind in messages (e.g. "a ugen", in "foo can't be the name of a list, \foo is a ugen")
		// - standsForItself: a name that has no value of its own, inside a line, without a method and with nothing after it, stands for
		//   itself (e.g. \random {\kick \snare} gives \kick or \snare), as a variable stands for its value (see parseCommand())
		// - methods: its methods, for autocompletion, their colors, and the methods named by its errors
		// - specs: the signatures of its methods, "" for no method, and "*" for any other method (see commandSpec())
		// - pythonName: its names are names of Python objects too, so they follow the rules of names of Python (see checkNewName())
		// - has: whether a name is of the kind, in the order of nameKinds(), so that a name defined as more than one kind is the first one
		// - dispatch: its handler, which returns whether it handled the name, and its output
		// - clear: removes all the names of the kind when the session is cleared, if they aren't removed elsewhere (see clearNamedObjects())
		// - resolve: whether a name with the part after its first dot stands for another name, with that part if it isn't used up
		//   (e.g. \waves.1 is \wave1, an item of a list that is the name of a table, and \x.\inst1 is \1.\inst1, of a variable that
		//   holds the name of a bar), see resolveChain(); it gives 1 and the name, 3 and an error, or 0 when it doesn't, and it gets
		//   the number of the parts of the chain
		struct NameKindEntry {
			NameKind kind;
			std::string article;
			bool standsForItself;
			std::vector<std::string> methods;
			std::map<std::string, CommandSpec> specs;
			bool pythonName;
			bool (*has)(Session& session, const std::string& name);
			std::pair<bool, CmdOutput> (*dispatch)(Session& session, CmdInput& cmdInput, int lineNum, int numLines);
			void (*clear)(Session& session);
			std::pair<int, std::string> (*resolve)(Session& session, const std::string& name, const std::string& part, size_t numParts) = nullptr;
		};
		// a chain of names and methods, left to right (e.g. \waves.1.cycles, where \waves.1 stands for \wave1, is \wave1.cycles, and
		// \outer.1.2.rec is \inner.2.rec and then \wave1.rec), as far as its parts stand for names (see NameKindEntry::resolve), with
		// error an error of a part, which is left empty when there is none
		std::string resolveChain(const std::string& token, std::string& error);
		static const std::vector<NameKindEntry>& nameKinds();
		static const NameKindEntry* nameKindEntry(NameKind kind);
		// the methods of a kind, written for an error (e.g. "amp, pan, play"), with more names after them (e.g. the stages of a ugen)
		static std::string methodsOf(NameKind kind, const std::vector<std::string>& more = {});
		// a new name of a kind, written without its backslash, checked: not a command, not a name of another kind, and for the kinds whose
		// names are names of Python objects, letters, digits, and _, starting with a letter or _, and not a word of Python (e.g. for)
		CmdOutput checkNewName(const std::string& plainName, NameKind kind);
		// the name forgotten by the editor (its color and autocompletion)
		void forgetName(const std::string& name);
		// the methods of commands whose arguments differ from those of their command (see commandTable()), by the command with its method
		// e.g. \score.seqstep takes no arguments, so inside a line a command after it is not its argument
		const std::map<std::string, CommandSpec> commandMethodSpecs = {
			{"\\score.seqstep", {ArgsMode::values, true}},
			{"\\editor.mode", {ArgsMode::values, true}},
			// \monitor alone takes a bar or loop as it is written (see cmdMonitor()), and its methods their values
			{"\\monitor.out", {ArgsMode::values}},
			{"\\monitor.follow", {ArgsMode::values}},
			{"\\monitor.midiport", {ArgsMode::values}},
			{"\\monitor.setup", {ArgsMode::values}},
		};
		NameKind nameKind(const std::string& name);

		// the engine functions of session.cpp: helpers of the commands, storing bars, loops, lists and instruments, score parts, pyo and audio
		bool isReservedName(const std::string& name); // the name with its backslash
		// a warning for ties at the end of bars of a loop that are followed by other notes, and are ignored (see tieAcrossBars() in utils.h)
		// or an empty string
		std::string tieWarning(int loopNdx);
		// with the sequencer stopped, \mute, \unmute, and \solo apply at once, instead of at the start of the next loop
		void applyMutesNow();
		// the handler of a command, from commandTable(), which parseCommand() calls by the name of the command
		//---------------------------------
		// arithmetic operations functions
		// an operation of two values, either of which can be a string (see variable), and its result, or an error
		std::string operate(const std::string& operand1, bool isString1, const std::string& operand2, bool isString2, int operationType,
				std::string& result, bool& resultIsString);
		// the value of a variable as an argument: a string in double quotes, and anything else as it is
		std::string quotedValue(const variable& var);
		std::pair<std::pair<std::string, std::string>, std::pair<int, double>> getArithmeticResult(std::string strOperand1, std::string strOperand2, int operationType);
		std::string stripValFromResult(std::pair<std::pair<std::string, std::string>, std::pair<int, double>> p);
		// a number as a string, an integer, or a float with up to 15 significant digits and without trailing zeros
		std::string formatNumber(double value, bool isFloatValue);
		//---------------------------------
		// clearing functions
		void clearBars();
		void clearLoops();
		void clearLists();
		void clearFunctions();
		void clearInstruments();
		//---------------------------------
		// miscellaneous functions
		int msToBPM(unsigned long ms);
		bool isQuoted(const std::string& s);
		//---------------------------------
		// send data to score parts
		void sendToParts(OscMessage m, bool delay);
		void sendBarToParts(int barIndex);
		// tells the part of an instrument that it is a rhythm staff (/rhythm), if it is one and it has a part
		void sendRhythmToPart(int instNdx);
		// asks the part of an instrument (LiveLily-part, see \instname.sendto) to run a line of LiveLily in its own session
		// (e.g. \clicktrack on, or \listaudiodev), and waits for its answer, a note, a warning, or an error, for at most two seconds
		// the part answers to a port of LiveLily's that the system chooses (partReplies), which the question tells it
		CmdOutput askPart(int instNdx, const std::string& line);
		// the methods of instruments (e.g. sendto, stack), which a stage of a stack of Pyo objects can't be called, and which the editor completes
		static const std::vector<std::string>& instrumentMethodNames();
		// the methods of the commands that have them (e.g. \score.play), by the command with its backslash
		// and of the names defined in a session (functions, lists, bars and loops, OSC clients and servers, variables), by their kind
		// for autocompletion (see Workspace::getMethodCompletions()), and for the colors of methods (see methodsMap)
		static const std::map<std::string, std::vector<std::string>>& commandMethodNames();
		static const std::map<NameKind, std::vector<std::string>>& nameMethodNames();
		// \instname.stack: classes of Pyo of pyo_classes.cpp (e.g. sineloop lowpass) added to the stack of the instrument, a Python object
		// named after it, to which the sequencer sends its notes (see pyoStackHelpers), which starts pyo if it hasn't started
		// the classes may be followed by the most notes the stack plays at once (e.g. sineloop lowpass 3), 1 if none, set when it is made
		// \instname.ugen makes the stack (replacing the one it has), and \instname.stack adds classes to the stack it has, which is an error
		// before \instname.ugen; the classes can be ugens (e.g. \instname.ugen \foo), which are copied with the values of their stages
		CmdOutput stackPyo(int instNdx, std::vector<std::string> classes, bool make);
		// \instname.stagename attribute value: sets an attribute of a stage of the stack to a number, or to an expression of the frequency
		// of the note (e.g. \instname.lowpass freq note/2), with numbers, note, + - * /, and brackets
		CmdOutput setPyoStage(int instNdx, const std::string& stageName, std::vector<std::string> args);
		// the same for a stage of any stack, of an instrument or of a ugen (named without its backslash), whose values follow its notes
		// only if it plays notes (followsNotes), and otherwise are numbers
		CmdOutput setStackStage(const std::string& name, std::vector<Instrument::PyoStage>& stack, const std::string& stageName,
				std::vector<std::string> args, bool followsNotes);
		// the classes of a stack or a ugen, where the name of a ugen stands for its classes (e.g. \foo lowpass), checked, as the names of
		// the classes with their paths (of a class that loads a file) and the values of the stages of the ugens they come from
		struct ResolvedStages {
			std::vector<std::pair<std::string, std::string>> classes;
			std::vector<std::vector<std::pair<std::string, std::string>>> values;
		};
		CmdOutput resolveStackClasses(const std::vector<std::string>& tokens, ResolvedStages& resolved);
		// the resolved stages added to a stack (see addPyoStages()), and their stages set to the values they come with
		CmdOutput addResolvedStages(const std::string& name, std::vector<Instrument::PyoStage>& stack, const ResolvedStages& resolved,
				int voices, bool ugen);
		// the classes of a stack or a ugen checked, as the names of the classes and their paths (of a class that loads a file)
		CmdOutput checkPyoClasses(const std::vector<std::string>& classes, std::vector<std::pair<std::string, std::string>>& stages);
		// the stages added to the stack of an instrument, or of a ugen, named without its backslash, with what the stages can be set to
		// written to summary, a line for every stage
		CmdOutput addPyoStages(const std::string& name, std::vector<Instrument::PyoStage>& stack,
				const std::vector<std::pair<std::string, std::string>>& stages, int voices, bool ugen, std::string& summary);
		// \ugen name {sineloop lowpass}: a stack of classes of Pyo that no instrument plays, made stopped, with play and stop
		// (see _LiveLilyUgen in pyo_classes.cpp), by its name with its backslash
		// with the amplitude of its tone generators (\name.amp), and where it plays (\name.pan, as Instrument::pan)
		struct Ugen {
			std::vector<Instrument::PyoStage> stages;
			bool playing = false;
			double amp = 1.0;
			// where it plays, and its position between the two channels (\name.out and \name.pan, as Instrument::out and pan)
			int out = 0;
			double pan = 0;
			// the ugen that moves where it plays (\name.pan \otherugen), with its backslash, or empty
			std::string panUgen;
		};
		// the classes of \ugen and \ugenname.stack checked, without a number of notes (see resolveStackClasses())
		CmdOutput checkUgenClasses(const std::vector<std::string>& classes, ResolvedStages& resolved);
		std::map<std::string, Ugen> ugens;
		// removes all the names of the kinds that have their own clear (ugens, envelopes, tables, and maps, see NameKindEntry)
		// when the session is cleared, silencing what plays
		void clearNamedObjects();
		// \env name {adsr 15 30 65 90}: an envelope, a Pyo object (see _LiveLilyEnv in pyo_classes.cpp) of a kind (adsr, ahdsr, hadsr,
		// hahdsr, linenv, expenv) with its breakpoints in percentages of its duration (dur, in seconds), by its name with its backslash
		struct Envelope {
			std::string kind;
			std::vector<std::string> points;
			// in milliseconds
			double dur = 1000;
			// the values its shape goes between, from 0 to 1 (see \envname.range)
			std::string low = "0", high = "1";
		};
		std::map<std::string, Envelope> envelopes;
		// the names of the envelopes, with their backslash, in an envelope or in arithmetic of envelopes (e.g. (\a*8), see cmdArithmetic())
		std::vector<std::string> envelopesIn(const std::string& token);
		// whether a token is an envelope, or arithmetic of envelopes and numbers only
		bool isEnvelopeExpression(const std::string& token);
		// whether a token is the note (of an instrument, in an attribute of its stack), or arithmetic of the note and numbers only
		static bool isNoteExpression(const std::string& token);
		// the breakpoints of a kind of envelope checked, or its default ones if there are none, or an error
		// and of the tables made of pairs (cos and curve, see \table), with table
		CmdOutput checkEnvelopeShape(const std::string& kind, std::vector<std::string>& points, bool table = false);
		// \table name {cos 0 0 50 1 100 0}: a Pyo table of a kind (cos, curve, hann, new), named after it (see _livelily_table_() in
		// pyo_classes.cpp), with the pairs of cos and curve, the tension and bias of curve, and the length of new in milliseconds
		struct Table {
			std::string kind;
			std::vector<std::string> points;
			double dur = 1000;
		};
		std::map<std::string, Table> tables;
		// starts pyo and runs the Python code of the stacks, ugens, and envelopes once (see pyoStackHelpers), or false if pyo can't start
		bool readyPyoHelpers();
		// \instname.pan left|right|center: the speakers the stack of the instrument plays from, in the Mixer of the stacks
		// where an instrument plays, its stack of Pyo and its SoundFont: left, right, center, or a channel of the output from 1 (see Instrument::pan)
		CmdOutput setPan(int instNdx, const std::string& where);
		// a destination of the output (see Instrument::pan) from left, right, center, or a channel number from 1, or an error
		// the position of \instname.pan, \ugenname.pan, and \clicktrack.pan: left, center, right, or a number from -1 (left) to 1 (right)
		// or an error (which says that a channel is set with out)
		std::string panPosition(const std::string& arg, const std::string& owner, double& position);
		// the channels of \instname.out, \ugenname.out, and \clicktrack.out: one channel, or two neighbouring ones (a pair, its left and right)
		// from 1, as a destination (0 for the first two, -a for the channels a and a + 1, or a for the channel a alone), or an error
		std::string outputChannels(std::vector<std::string> args, const std::string& owner, int& destination);
		// the channels of a destination of the output (see outputChannels()), from 0: a pair, or one channel
		// monitoring (see \monitor): the channels of the monitor (e.g. headphones, 1 and 2 by default), the channels
		// of the PA that are copied to them while nothing is monitored (see App::onAudioOut()), if monitorFollowOn, the MIDI port the
		// monitored MIDI instruments play to (from 0, or -1 for none), and whether a bar is monitored now, which the sequencer sets
		std::atomic<int> monitorOut{0};
		std::atomic<bool> monitorFollowOn{false};
		std::atomic<int> monitorFollow{0};
		int monitorMidiPort = -1;
		std::atomic<bool> monitoring{false};
		// the SoundFonts the twins of monitored instruments play, by instrument (see monitorBarLoop()), kept for the next time
		std::map<int, int> monitorSoundFontTwins;
		// and the stack slots their SoundFonts go through, when the SoundFonts of the instruments go through their stacks, and the names
		// of the copies of the Pyo stacks (see _livelily_stack_twin_())
		std::map<int, int> monitorStackSlots;
		std::set<std::string> monitorPyoTwins;
		// a sound of its own that an instrument is monitored with, in place of a twin of its own sound (see \monitor.setup): a ugen, whose
		// stack is copied when it is monitored, with the most notes it plays at once (0 for those of the instrument), or a SoundFont
		// a SoundFont can go through a stack (classes of Pyo and ugens, whose tone generators are layered with it), in a stack slot
		struct MonitorSetup {
			std::string ugen;
			int voices = 0;
			bool soundFont = false;
			std::vector<std::string> classes;
		};
		std::map<int, MonitorSetup> monitorSetups;
		// the handles of the SoundFonts of the setups, by instrument, kept for the next setup with a SoundFont
		std::map<int, int> monitorSetupSoundFonts;
		CmdOutput monitorSetup(std::vector<std::string> args);
		// the stack slots of the SoundFonts of the setups that go through stacks, by instrument
		std::map<int, int> monitorSetupSlots;
		void freeMonitorSetupSlot(int index)
		{
			auto slot = monitorSetupSlots.find(index);
			if (slot == monitorSetupSlots.end()) return;
			soundFontSlots[slot->second] = false;
			monitorSetupSlots.erase(slot);
		}
		static std::string monitorTwinName(const std::string& instName) { return "_livelily_monitor_" + instName; }
		CmdOutput cmdMonitor(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput monitorBarLoop(const std::string& barLoopName, int loopIndex, const std::vector<std::string>& args);
		// \instname.out: where an instrument plays, its stack and its SoundFont
		CmdOutput setOut(int instNdx, std::vector<std::string> args);
		// the SoundFont of an instrument goes through a stack made on it, as its first stage, soundfont (see \instname.stack), in a slot
		// of the input of Pyo (see SoundFontPlayer::toStack), and its level, pan, and channels are those of the stack; freed when the stack
		// is made again, or the instrument is removed, when the SoundFont plays from its own channels again
		CmdOutput routeSoundFont(Instrument& inst);
		// the position of the SoundFont of an instrument that doesn't go through a stack: its pan, or the value of the ugen that moves it
		// (see updatePans()), or none in the center, where it plays in its own stereo (see SoundFontPlayer::setPosition()), or an error
		std::string placeSoundFont(Instrument& inst);
		void freeSoundFontSlot(Instrument& inst);
		std::string soundFontStageNote(Instrument& inst);
		// \instname.remove stage: a stage taken out of the stack of an instrument, soundfont its SoundFont, which it doesn't play any more
		// (see releaseSoundFont()), with a warning if filters or effects are left without a tone generator or a SoundFont
		CmdOutput removeStackStage(int instNdx, const std::string& stageName);
		// \instname.clear: the stack of an instrument, and its SoundFont, all gone
		CmdOutput clearStack(int instNdx);
		void releaseSoundFont(Instrument& inst);
		// whether the stack of an instrument or a ugen has a tone generator (or a SoundFont), for the warnings of remove, and for
		// a SoundFont, which an instrument can play only if its stack has none (and then goes first)
		bool stackHasSource(const std::string& name);
		// the warning of filters and effects left without a source, by the name with its backslash, and the method that adds one
		std::string noSourceWarning(const std::vector<Instrument::PyoStage>& stack, const std::string& owner, bool instrument);
		std::vector<bool> soundFontSlots = std::vector<bool>(SoundFontPlayer::stackSlots, false);
		// whether a name is the name of a stage of a stack: the name of a class of pyo_classes.cpp, numbered or not (e.g. lowpass2)
		bool isPyoStageName(const std::string& name);
		// whether the Python code of the stacks, and of each class, has been run in the interpreter
		bool pyoStackReady = false;

		std::set<std::string> pyoClassesDefined;
		std::shared_ptr<OscReceiver> partReplies;
		void sendLoopToParts();
		void sendSizeToPart(int instNdx, int size);
		void sendNumBarsToPart(int instNdx, int numBars);
		void sendAccOffsetToPart(int instNdx, float accOffset);
		void sendLoopIndexToParts();
		void sendScoreChangeToPart(int instNdx, bool scoreChange);
		void sendScoreBelowToPart(int instNdx, bool below);
		void sendChangeBeatColorToPart(int instNdx, bool changeBeatColor);
		void sendFullscreenToPart(int instNdx, bool fullscreen);
		void sendCursorToPart(int instNdx, bool cursor);
		//---------------------------------
		// debugging
		void printVector(std::vector<int> v);
		void printVector(std::vector<std::string> v);
		void printVector(std::vector<float> v);
		//---------------------------------
		// string/char state query functions
		bool isNumber(const std::string& str);
		bool isFloat(const std::string& str);
		//---------------------------------
		// index/char location functinos
		std::vector<int> findRepetitionInt(std::string str, int multIndex);
		int findNextStrCharIdx(std::string str, std::string compareStr, int index);
		bool areBracketsBalanced(std::string str);
		bool areBracketsBalanced(std::vector<std::string> v);
		//---------------------------------
		// string handling
		std::vector<int> findIndexesOfCharInStr(std::string str, std::string charToFind);
		std::vector<std::string> tokenizeString(const std::string& str, const std::string& delimiter, bool addDelimiter=false);
		std::map<size_t, std::string> tokenizeStringWithNdxs(std::string str, std::string delimiter);
		int findMatchingBrace(const std::string& s, size_t openPos);
		std::string genStrFromVec(const std::vector<std::string>& vec);
		//---------------------------------
		// list functions
		std::string storeList(std::string str, int lineNum, int numLines);
		CmdOutput traverseList(int numLines);
		//---------------------------------
		// new bar/loop functions
		int storeNewBar(std::string barName);
		void storeNewLoop(std::string loopName);
		void deleteLastBar();
		// deletes a bar of any index, of all the instruments, or of those that have passed it (as an error of its definition does)
		void deleteBar(int bar, bool onlyPassed);
		// a bar defined again while it plays: the hidden bar it is defined as (its name, with ~next), the bar it is the new version
		// of (-1 when none is being defined), and the loop that played next before (which defining the hidden bar would change)
		static std::string nextVersionName(const std::string& barName) { return barName + "~next"; }
		int deferredTarget = -1;
		// whether a bar (or \bars) that is being defined has opened a scope of variables, which its \var defines and \global
		// declares in, as those of a function call (see variableFrames in parser.cpp), and which ends with the bar
		bool barScopeOpen = false;
		void openBarScope();
		int deferredSavedTempLoop = -1;
		// the swaps of bars that the sequencer has done, or all of them if it doesn't play (see SharedData::BarSwap)
		void finishBarSwaps();
		void deleteLastLoop();
		int getBaseDurValue(std::string str, int denominator);
		std::pair<int, std::string> getBaseDurError(std::string str);
		//---------------------------------
		// functions that return API I/O for commands
		CmdOutput genError(std::string str);
		CmdOutput genWarning(std::string str);
		CmdOutput genNote(std::string str);
		// the output of a command, which replaces the command and its arguments in the line it is in
		// or only the command, if keepArgs is true, so that its arguments stay in the line after it (e.g. a bar name, which ignores what follows it)
		CmdOutput genOutput(std::string str, bool keepArgs = false);
		CmdOutput genOutput(std::vector<std::string> v, bool keepArgs = false);
		CmdOutput genOutputFuncs(std::pair<int, std::string> p);
		CmdInput genCmdInput(std::string str);
		CmdInput genCmdInput(std::vector<std::string> v);
		// end of command API I/O functions
		void initPyo();
		CmdOutput functionFuncs(std::vector<std::string>& commands);
		int getLastLoopIndex();
		int getLastBarIndex();
		int getPrevBarIndex();
		int getPlayingBarIndex();
		CmdOutput stripLineFromBar(std::vector<std::string> tokens, int lineNum, int numLines);
		std::vector<std::string> tokenizeChord(std::string str, bool includeAngleBrackets = false);
		std::vector<std::string> detectRepetitions(std::vector<std::string> tokens);
		//---------------------------------
		// various commands for the score
		CmdOutput scoreCommands(std::vector<std::string>& originalCommands, int lineNum, int numLines);
		CmdOutput maestroCommands(std::vector<std::string>& commands, int lineNum, int numLines);
		//---------------------------------
		// instrument functions
		void initializeInstrument(std::string instName);
		// gives the instruments added after the first numInstsBefore ones (with \insts.add) an empty bar for every bar defined before them
		// in the sequencer and the score, and moves the bindings of functions to the beat, bars, etc., which follow the instruments
		void addedInstruments(int numInstsBefore);
		// removes an instrument (with \insts.remove) from the sequencer and the score, and gives the instruments after it the indexes before
		void removeInstrument(int instNdx);
		void fillInMissingInsts(int barIndex);
		// the settings of the audio stream, from \samplerate, \buffersize, the channels, and the devices
		AudioSettings audioSettings();
		// sets up the sound stream for the click track, if pyo hasn't set it up already
		void startSoundStream();
		// the instrument whose staff an instrument is drawn on, which is the instrument itself if it is not merged into another one
		int mergeHostOf(int instNdx);
		// sets the voices of all instruments, and lays out all bars again
		void updateMergedVoices();

		// the parser (parser.cpp): parsing lines of code, the commands and their signatures, and the names of a session
		// parses lines (each with its line number in the editor, used for tracebacks), and finishes any bar they define
		// returns the first error, or the result of the last line if there is no error
		// nextBarsPass is true when \bars parses its lines again for its next bar (see the end of parseLines())
		std::pair<int, std::string> parseLines(const std::vector<std::pair<int, std::string>>& lines, int numLines, bool stopOnError, bool nextBarsPass = false);
		// definitions with curly brackets can be written in one or more lines, and this brings them to the form the parser expects
		// \loop and \list in more lines are joined into one line, and \bar and \bars in one line are split into one line per statement
		std::vector<std::pair<int, std::string>> normalizeDefinitionLines(const std::vector<std::pair<int, std::string>>& lines);
		// keeps only the values of \time, \tempo, or \beatat in cmdInput, and returns the rest of the line
		std::vector<std::string> splitBarCommandArgs(CmdInput& cmdInput);
		std::pair<int, std::string> parseString(std::string str, int lineNum, int numLines);
		// stores a line of the body of the function being defined
		std::pair<int, std::string> storeFunctionLine(const std::string& str, int lineNum, int numLines);
		// calls a function bound to an instrument, the beat, the framerate etc.
		// called from the sequencer thread and from update()
		void callBoundFunction(const std::string& funcName, const std::string& args = "");
		// splits a line into tokens, keeping strings in quotes, chords in angle brackets, and curly brackets as tokens of their own
		std::vector<std::string> tokenizeLine(const std::string& input, std::vector<TokenPos>* positions = nullptr);
		// evaluates a sequence of tokens that starts with a command, which is left as it is: the commands after it are replaced by their outputs
		// each with its arguments, according to its mode (see CommandSpec), e.g. a melodic line, or the arguments of a command (see evalArgs())
		CmdOutput evaluateTokens(std::vector<std::string> tokens, int lineNum, int numLines, std::vector<TokenPos> positions = {});
		CmdOutput parseCommand(CmdInput cmdInput, int lineNum, int numLines);
		// evaluates the arguments of a command according to its mode (see CommandSpec), before parseCommand() runs its handler
		CmdOutput prepareArgs(CmdInput& cmdInput, const CommandSpec& spec, int lineNum, int numLines);
		// the name of a definition given by an expression (see CommandSpec::evaluatesName), evaluated in place of the expression
		CmdOutput evaluateName(CmdInput& cmdInput, int lineNum, int numLines);
		// a word written among the arguments of a command that takes strings in quotes (see CommandSpec::quotedStrings)
		CmdOutput checkQuotedStrings(const CmdInput& cmdInput);
		bool writtenWithoutBrackets(const std::string& line);
		// the items of the traverses that run, the innermost last, whose lines have them in place of $ (see traverseList())
		std::vector<std::string> runningTraverseItems;
		// the pane \editor.pane has given the keys to in the run of lines that runs (from 0), which gets them once the lines have run, and
		// which the methods of \editor that come after it act on (e.g. \editor.type, and \editor.mode), or -1 for the pane of the code
		int editorPaneTarget = -1;
		// the value of $[x], the argument at the index x (see evalArgs())
		CmdOutput argIndexValue(const std::string& token, int lineNum, int numLines);
		// the characters of the line to highlight for an error, from the places of the tokens of the command that runs (see errorTarget)
		void setErrorTarget(const std::string& cause);
		// the end of the expression that starts at start: a token, or a command with its argument and the curly brackets after it
		size_t expressionEnd(const std::vector<std::string>& tokens, size_t start);
		// the arguments of a command at the start of a line, from first on: all of them in a line without curly brackets, and otherwise
		// one argument, curly brackets, or both, whose curly brackets are dropped (grouped says so), and anything after them an error
		CmdOutput takeLineArgs(std::vector<std::string>& tokens, size_t first, const std::string& command, bool& grouped,
				std::vector<TokenPos>* positions = nullptr);
		CommandHandler commandHandler(const std::string& name);
		CmdOutput cmdTime(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdTempo(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdBeatat(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdTuplet(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdOttava(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdCluster(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdArpeggio(CmdInput& cmdInput, int lineNum, int numLines);
		static const std::vector<std::string>& arpeggioDirections();
		static const std::vector<std::string>& expandWords();
		// the chords written by their names in a melodic line (e.g. <c'm7>4) as the chords of their notes, or an error
		std::string expandNamedChords(std::vector<std::string>& tokens);
		// the duration of an arpeggio, which its last note carries after this mark, given to the note after it that has none
		static constexpr char arpeggioDurationMark = '\x06';
		void stickyArpeggioDurations(std::vector<std::string>& tokens);
		CmdOutput cmdTranspose(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdClef(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdEuclide(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdApply(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdPpqn(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdMidiclock(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdInstorder(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdPrint(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdIf(CmdInput& cmdInput, int lineNum, int numLines);
		// \equal, \greater, and \less {a b}, which give 1 or 0
		CmdOutput cmdCompare(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdRepeat(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdBreak(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdContinue(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdOsc(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdOscserver(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdUgen(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdEnv(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdTable(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdReturn(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdNuminsts(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdNumpanes(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdBarnum(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdBeatcount(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdInsts(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdMerge(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdGroup(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdScore(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdEditor(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdCursor(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdBar(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdLoop(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdBars(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdRandom(CmdInput& cmdInput, int lineNum, int numLines);
		// converts a MIDI note number to a note of LiveLily, e.g. 60 to c' and 60.5 to cih'
		CmdOutput cmdMtol(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdLtom(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdRound(CmdInput& cmdInput, int lineNum, int numLines);
		// \note 4: the duration of a note in milliseconds (4 a quarter, 8 an eighth, 4. a dotted quarter), at the tempo of the bar that plays
		// and the speed of the score, or at 120 BPM when the sequencer doesn't play (see noteWholeMs())
		CmdOutput cmdNote(CmdInput& cmdInput, int lineNum, int numLines);
		// \mstohz and \hztoms: 1000 divided by the value, a period in milliseconds to a frequency, and back
		CmdOutput cmdMsHz(CmdInput& cmdInput, int lineNum, int numLines);
		// the duration of a whole note in milliseconds now: of the bar that plays, at the speed of the score, or 2000 (120 BPM)
		double noteWholeMs();
		// the lines that set an attribute of a stage of a stack (of an instrument or a ugen) with \note, which run again whenever the bar
		// that plays, its tempo, or the speed changes, or the sequencer starts or stops, so that the attribute follows the tempo; by the
		// owner, the stage, and the attribute, with the pane of the line; a line set without \note, or that gives an error, is dropped
		struct NoteFollower {
			std::string line;
			int pane;
		};
		std::map<std::string, NoteFollower> noteFollowers;
		std::mutex noteFollowersMutex;
		std::string noteFollowersState;
		// the line that runs (as parseString() gets it), and whether \note has been evaluated in it (see trackNoteFollower())
		std::string currentLine;
		bool noteInLine = false;
		void trackNoteFollower(const std::string& owner, const std::string& stage, const std::string& attribute);
		// runs the lines of noteFollowers again, if what they depend on has changed, from the main thread (see App::update())
		void updateNoteFollowers();
		CmdOutput cmdMap(CmdInput& cmdInput, int lineNum, int numLines);
		// \map x {-1 1 0 200}: a map of a value from one range to another, called by its name with the value (e.g. \x 0.5 gives 150)
		struct Mapping {
			double fromLow, fromHigh, toLow, toHigh;
		};
		std::map<std::string, Mapping> mappings;
		// whether the clusters of the bars defined from then on are filled with quarter tones (see \cluster.microtones)
		bool clusterMicrotones = false;
		// \score.record "file.wav": the recording of all that reaches the speakers, from \score.play until the sequencer stops
		// (see recorder.h, and App::onAudioOut(), which gives it the output)
		AudioRecorder recorder;
		// stops the recording once the sequencer has stopped, and its tail has passed, every frame (see App::update())
		void updateRecording();
		// the pans of the SoundFonts of the instruments that a ugen moves (\instname.pan \ugenname), from the signal of the ugen
		// in every frame, as a SoundFont is not a stream of Pyo
		void updatePans();
		// the milliseconds a recording goes on after the sequencer stops (\score.record "file.wav" tail 2000), and when it stops
		long recordTailMs = 0;
		uint64_t recordStopAtMs = 0;
		std::pair<bool, CmdOutput> isMapping(std::vector<std::string>& commands);
		// writes bars to a MusicXML or MIDI file (\barname.export, \loopname.export, and \score.export, see ScoreExporter)
		// with the arguments of the method (the format and the path, if any), and the name of the file if there is no path
		CmdOutput exportScore(const std::vector<ExportBar>& bars, const std::string& name, const std::vector<std::string>& args);
		// \trill.speed and \trill.to, the speed of trills and the note they go to, as it is written for \trill.to
		CmdOutput cmdTrill(CmdInput& cmdInput, int lineNum, int numLines);
		std::string trillToName;
		// \sndfont.gain, the gain of the SoundFonts
		CmdOutput cmdSndfont(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdList(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdExpand(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdFromosc(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdRemaining(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdSolo(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdSolonow(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdMute(CmdInput& cmdInput, int lineNum, int numLines);
		// \all, all the instruments, for \mute, \unmute, \solo, and their versions that apply at once, stands for itself
		CmdOutput cmdAll(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdUnmute(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdMutenow(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdUnmutenow(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdFunction(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdTune(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdListmidiports(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdOpenmidiport(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdOpeninmidiport(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdShellbind(CmdInput& cmdInput, int lineNum, int numLines);
		// \variable (or \var) name [value] defines a variable, or gives it a new value
		CmdOutput cmdVariable(CmdInput& cmdInput, int lineNum, int numLines);
		// \global name [value]: inside a function, the variable is the global one (otherwise a variable defined in a function is local)
		CmdOutput cmdGlobal(CmdInput& cmdInput, int lineNum, int numLines);
		// the value of a variable, of \var or of its set method, from the tokens written for it (see cmdVariable())
		CmdOutput variableValue(const std::vector<std::string>& valueTokens, const std::string& command, variable& var, int lineNum, int numLines);
		// the variable of a name (with its backslash): the local one of the function that runs, unless it declares the name global
		// and otherwise the global one, or nullptr
		variable* findVariable(const std::string& name);
		// the variables a variable of a name is defined in: the local ones of the function that runs, unless it declares the name global
		std::unordered_map<std::string, variable>& variableScopeFor(const std::string& name);
		// \paths.init, \paths.add, \paths.remove, and \paths.clear, of the paths the user adds to the search paths, and \paths alone lists them all
		CmdOutput cmdPaths(CmdInput& cmdInput, int lineNum, int numLines);
		// \import file [file ...] runs LiveLily files, and \from file \import function [function ...] defines only functions of a file
		CmdOutput cmdImport(CmdInput& cmdInput, int lineNum, int numLines);
		// \scope.range x: the amplitude range of the oscilloscope, or the range, without x
		CmdOutput cmdScope(CmdInput& cmdInput, int lineNum, int numLines);
		// \after ms { lines }: runs the lines once that many milliseconds have passed, and goes on at once (see runScheduledLines())
		CmdOutput cmdAfter(CmdInput& cmdInput, int lineNum, int numLines);
		// the lines of \after, when they run, the pane and the line of the editor that ran \after (-1 for none, e.g. a bound function)
		struct ScheduledLines {
			std::chrono::steady_clock::time_point due;
			std::vector<std::pair<int, std::string>> lines;
			int pane;
			int line;
		};
		std::vector<ScheduledLines> scheduledLines;
		// \after can run in a bound function, in the thread of the sequencer, and its lines run in the main thread
		std::mutex scheduledLinesMutex;
		// runs the lines of \after whose time has come (all of them with all, in the order of their times, as the tests do), in the
		// main thread (see App::update()), with their first error, or their notes, at the line of \after
		void runScheduledLines(bool all = false);
		// \after collects its lines as \repeat does (see collectingRepeat), and schedules them instead of running them (-1 for \repeat)
		double repeatAfterMs = -1;
		int afterPane = 0;
		int afterLine = -1;
		// the line of the \after whose lines run, where an \after in them shows its messages too (-1 when none runs)
		int runningAfterLine = -1;
		// \reload name: runs an imported file again, as importlib.reload() of Python does with a module, its definitions replacing
		// what they defined before (see reloadDepth)
		CmdOutput cmdReload(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdFrom(CmdInput& cmdInput, int lineNum, int numLines);
		// \eval "code" runs a string as code, and inside a line gives the value of one line of code
		CmdOutput cmdEval(CmdInput& cmdInput, int lineNum, int numLines);
		// the code of \eval, with its argument evaluated
		CmdOutput runEvalCode(CmdInput& cmdInput, int lineNum, int numLines);
		// \and, \or, \xor, and the bitwise \bitand, \bitor, \bitxor, \bitleft, and \bitright, of the values after them
		CmdOutput cmdLogic(CmdInput& cmdInput, int lineNum, int numLines);
		// an error, with the characters of the line that cause it, which the editor highlights (see errorCause in parser.cpp)
		CmdOutput genErrorAt(const std::string& cause, const std::string& message);
		// \arg x gives the argument at the index x of the function that runs, as $[x] does (see rewriteArgIndexes())
		CmdOutput cmdArg(CmdInput& cmdInput, int lineNum, int numLines);
		// the argument at an index, which is a value (e.g. 3, or what \add \i 1 gives), or an error
		CmdOutput argAtIndex(const std::string& index);
		// $[x] in a line, outside strings, written as \arg {x}, which runs when its line runs, so x can be a variable of that line
		static std::string rewriteArgIndexes(const std::string& str);
		// {$[x]} in a string, replaced by the argument at the index x without its quotes, as in an f-string of Python
		CmdOutput interpolateArgIndexes(std::string& token, int lineNum, int numLines);
		// *\listname (or *\listname.2, an item that is a list) in place of the items of the list, as they are written, or an error
		std::string expandListStars(std::vector<std::string>& tokens, std::string& cause);
		// an error for $n left in a line outside the lines of \repeat, or an empty string
		static std::string strayRoundError(const std::vector<std::string>& tokens);
		// whether a value holds, as the condition of \if: unless it is 0 or empty
		bool valueHolds(const std::string& value);
		// \barname.insert \inst notes: the bar defined again from its text, with the melodic line of an instrument it has no line of
		CmdOutput addLineToBar(const std::string& barName, const std::vector<std::string>& args, int lineNum, int numLines, bool change = false);
		// a text with \n as new lines and \t as tabs, unless they start a command or a name (e.g. \time), for \editor.type and \eval
		std::string expandEscapes(const std::string& text);
		// how deep the lines that run are in code that is not in a pane (of \eval, or an imported file), which no line of a pane shows
		int codeOutsideEditor{};
		// the file a name of \import is (the name, with .lyv added, in the folder of the file of the pane, the user's paths, or the search paths)
		std::filesystem::path findImportFile(const std::string& name);
		// runs the lines of a file, or only the definitions of the functions named, and gives its first error (or warning) at the line of \import
		CmdOutput importFile(const std::filesystem::path& file, const std::vector<std::string>& functions, int numLines);
		// the files being imported (an imported file can import too), whose messages are kept from the editor, as their line numbers are
		// those of the file, and the level of the function bodies the import runs at (see setTracebackAt())
		struct ImportState {
			size_t bodyLevel;
			std::pair<int, std::string> firstError{0, ""};
			int errorLine{-1};
			// the notes of the lines too (of \after, which shows them at its line, see runScheduledLines())
			bool keepNotes{false};
			std::string notes;
		};
		std::vector<ImportState> importStates;
		// the files \import has run without errors, which it doesn't run again, as Python imports a module once
		std::set<std::string> importedFiles;
		// how deep the lines that run are in files that \reload runs again, where \var, \list, \osc, \oscserver, and \insts.init
		// of names that exist replace them (or keep them) instead of being errors, as the file defined them the first time
		int reloadDepth = 0;
		// \add, \subtract, \multiply (\mult), \divide (\div), and \modulo, of the numbers (or the strings, which \add joins) after them
		CmdOutput cmdArithmetic(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdMinMax(CmdInput& cmdInput, int lineNum, int numLines);
		// \wait ms stalls LiveLily for ms milliseconds (not in a function bound to an instrument, which the sequencer runs)
		CmdOutput cmdWait(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdAbs(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdShellunbind(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdOpenoutmidiport(CmdInput& cmdInput, int lineNum, int numLines);
		// open a MIDI port, or give an error (see \openmidiport, \openoutmidiport, and \openinmidiport)
		std::string openOutMidiPort(int midiPort);
		std::string openInMidiPort(int midiPort);
		CmdOutput cmdCtlchange(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdPgmchange(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdNotedur(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdListserialports(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdOpenserialport(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdSerialwrite(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdSerialprint(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdMousex(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdMousey(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdMouse(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdCloseserialport(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdSystem(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdClicktrack(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdPystr(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdActive(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdInactive(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdSendkeys(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdSendlines(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdMaestro(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdFramerate(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdListaudiodev(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdSetaudiodev(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdSetinaudiodev(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdSetoutaudiodev(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdSamplerate(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdBuffersize(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdNchannels(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdInchannels(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdOutchannels(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdLivelily(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdPython(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdAccoffset(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdHelp(CmdInput& cmdInput, int lineNum, int numLines);
		CmdOutput cmdCommands(CmdInput& cmdInput, int lineNum, int numLines);
		std::pair<int, std::string> checkNameAvailability(std::string structType, std::string s);
		// inside \bars, keeps the arguments of a command like \time, \tempo or \beatat for the bar being parsed
		// e.g. "\tempo 4 = 60 | 4 = 90" keeps "4 = 60" for the first bar and "4 = 90" for the second
		CmdOutput selectBarOfBarsCommand(CmdInput& cmdInput);
		// the ratio of a tuplet (e.g. {3, 2} for 3/2), or {0, 0} if it is not valid
		std::pair<int, int> tupletRatio(const std::string& str);
		// the value of an ottava (-2 to 2), and whether it is valid
		std::pair<bool, int> ottavaValue(const std::string& str);
		std::pair<int, std::string> parseMelodicLine(std::vector<std::string> v, int lineNum, int numLines);
		// the parsing of a melodic line, which parseMelodicLine() calls, and gives the token of its error as the hint of the error
		std::pair<int, std::string> parseMelodicLineTokens(std::vector<std::string> tokens, int lineNum, int numLines);
		std::pair<int, std::string> parseBarLoop(std::string str, int lineNum, int numLines);
		std::pair<bool, CmdOutput> isInstrument(std::vector<std::string>& commands, int lineNum, int numLines);
		std::pair<bool, CmdOutput> isBarLoop(std::vector<std::string>& commands, bool isMainCmd, int lineNum, int numLines);
		std::pair<bool, CmdOutput> isFunction(std::vector<std::string>& commands, int lineNum, int numLines);
		// the append, insert, index, and remove methods of a list (see isList())
		// the values of the items of a list, evaluated, with the names of bars, loops, and functions as they are written, and the items of the
		// lists named, with spliceLists (see cmdList() and listMethod())
		CmdOutput listValues(std::vector<std::string> args, bool spliceLists, std::vector<std::string>& values, int lineNum, int numLines);
		CmdOutput listMethod(const std::string& listName, const std::string& method, std::vector<std::string> args, int lineNum, int numLines);
		std::pair<bool, CmdOutput> isList(std::vector<std::string>& commands, int lineNum, int numLines);
		std::pair<int, std::string> listItemExists(long listItemNdx, const std::string& listName);
		std::pair<bool, CmdOutput> isOscClient(std::vector<std::string>& commands, int lineNum, int numLines);
		std::pair<bool, CmdOutput> isUgen(std::vector<std::string>& commands);
		std::pair<bool, CmdOutput> isEnvelope(std::vector<std::string>& commands);
		std::pair<bool, CmdOutput> isTable(std::vector<std::string>& commands);
		std::pair<bool, CmdOutput> isOscServer(std::vector<std::string>& commands, int lineNum, int numLines);
		std::pair<bool, CmdOutput> isGroup(std::vector<std::string>& commands, int lineNum, int numLines);
		std::pair<bool, CmdOutput> isVariable(std::vector<std::string>& commands, bool isMainCmd, int lineNum, int numLines);
		// the tokens of a melodic line made by \apply, from its arguments, or an error (see the \apply command)
		std::pair<std::string, std::vector<std::string>> applyToLine(const std::vector<std::string>& args);
		// the output of a list item, which is evaluated if it is a command (see the items of \list in CommandSpec)
		CmdOutput listItemOutput(std::pair<int, std::string> item, int lineNum, int numLines);
		// parseString() is also called from the sequencer thread (functions bound to instruments, beats etc.)
		// but the editors must only be modified from the main thread, as they are drawn there
		// so tracebacks set from other threads are queued and applied in update()
		void setEditorTraceback(int errorCode, std::string errorStr, int lineNum);
		void releaseEditorTraceback(int lineNum);
		// sets a traceback in the line numbers of a running function body (level, see bodyFrames in parser.cpp), or of the editor (level -1)
		void setTracebackAt(int level, int errorCode, const std::string& message, int lineNum);
		// the line of the editor a line runs from (see parser.cpp)
		int editorLine(int lineNum);
		// the error for defining a name that is already the name of another kind, or an empty string
		std::string nameTakenError(const std::string& name, NameKind kind);
		// the signature of the command of a token, e.g. \bar, \insts.init, or \myloop.goto (the default one, if it has none)
		CommandSpec commandSpec(const std::string& written);
		// whether a function takes arguments when it is called: its body uses them ($1 etc.), and none are set with .setargs
		bool functionTakesArgs(const std::string& name);
		// evaluates the arguments of a command (see CommandSpec): the commands in them are replaced by their outputs
		CmdOutput evalArgs(std::vector<std::string> args, int lineNum, int numLines, std::vector<TokenPos> positions = {});
		// evaluates the arguments of a command with names: instrument names are taken as written, and other commands are evaluated

		// the data the sequencer plays (instruments, bars, loops, tempi, functions), which it shares with the parser (see utils.h)
		SharedData sharedData;
		Sequencer sequencer;
		// set by \score.play, and the sequencer starts at the next update of the app
		bool startSequencer{};

		// the data directory of LiveLily (bin/data), where relative paths start, e.g. of a SoundFont, set by the app at its start
		std::string dataDirectory;
		// where \help looks for help files (in their help folders), in order, which the front end sets (see paths.h)
		std::vector<std::filesystem::path> searchPaths;
		// the paths the user adds to the search paths (\paths), searched before them, by \help and by \import
		std::vector<std::filesystem::path> userPaths;
		// the search paths with the user's first
		std::vector<std::filesystem::path> allSearchPaths() const;

		// the languages of the code of the panes
		enum languages {livelily, python};
		// the names of the code (commands, and the names defined in a session) with their colors in the editor
		// by language and first character, and the colors that can be set by name
		std::map<int, std::map<char, std::map<std::string, Color>>> commandsMap;
		// the colors of words that are methods only right after a dot, in LiveLily (e.g. the stages of a stack of Pyo, \violin.lowpass)
		// which elsewhere keep their color in commandsMap (e.g. lowpass, the name of a class, in \violin.stack sineloop lowpass)
		std::map<std::string, Color> methodsMap;
		std::map<std::string, Color> colorNameMap;
		// which words the editor splits at digits when it colors them (e.g. the duration of c''4), see Editor::drawText()
		std::vector<std::string> commandsToNotTokenize;
		std::vector<std::string> keywords;
		// the colors of the instruments in the piano roll and the step sequencer, in the order they are created
		std::vector<std::string> instrumentColors = {"magenta", "green", "yellow", "cyan", "violet", "orchid", "orange"};

		// variables (e.g. x = 5), by their names
		std::unordered_map<std::string, variable> variables;

		// lists (\list): their items by their indexes, and their indexes by their names
		std::map<int, std::list<std::string>> listMap;
		std::map<std::string, int> listIndexes;
		bool storingList{};
		int lastListIndex{};
		int listIndexCounter{};
		bool traversingList{};
		// the lines of \list.traverse, with their line numbers, and how many curly brackets are still open while they are collected
		std::vector<std::pair<int, std::string>> traverseLines;
		int traverseDepth = 0;
		// \if condition \then { lines }: the lines run if the condition holds (see cmdIf()), and lines in more lines of the editor are collected
		// until their closing curly bracket (collectingIf), with how many curly brackets are still open, and whether they run
		// the notes of the lines that have printed in this run of a line (e.g. \print in the body of a function, at its line and at the line
		// of the call), by the function whose line numbers they are in and the line (see lineNoteKey() in parser.cpp)
		// which aren't cleared by the lines after them, and to which more notes are added below
		// (see setEditorTraceback()), and how deep parseString() is called, so that they start again with every line
		std::map<std::string, std::string> lineNotes;
		int parseDepth = 0;
		bool collectingIf{};
		int ifDepth = 0;
		bool ifHolds{};
		// the kind of the branch whose lines are collected (0 \if, 1 \elseif, 2 \else), and the chain it is in: whether an \elseif
		// or \else can come (after \if or \elseif), and whether a branch of it has run
		int ifKind = 0;
		bool ifChainActive{};
		bool ifChainTaken{};
		// an \if or \elseif whose \then is in the next line: whether its condition holds, its kind, and its line
		bool ifAwaitingThen{};
		bool ifThenHolds{};
		int ifThenKind = 0;
		int ifConditionLine = 0;
		// runs the lines of a branch, if it holds, and sets the chain after it
		CmdOutput finishIfBranch(int numLines);
		std::vector<std::pair<int, std::string>> ifLines;
		// runs the lines of an \if that holds, as the body of a function runs (in chunks, see isFunction())
		CmdOutput runIfLines(int numLines);
		// runs lines in chunks, as the body of a function, up to an error, or a \break or \continue (see cmdBreak())
		CmdOutput runLines(const std::vector<std::pair<int, std::string>>& lines, int numLines, const std::string& command,
				std::vector<BracketChunk>* chunks = nullptr);
		// \repeat: its lines in many lines, collected until their closing curly bracket, how many curly brackets are still open
		// and how many times they run (see cmdRepeat())
		bool collectingRepeat{};
		int repeatDepth = 0;
		int repeatCount = 0;
		// the variable of \repeat 3 as i, which gets the number of the round, or empty
		std::string repeatVariable;
		std::vector<std::pair<int, std::string>> repeatLines;
		CmdOutput runRepeat(int numLines);
		// whether \break or \continue stop the lines of a loop, and taking them in the loop they are for (see parser.cpp)
		bool loopInterrupted();
		// whether the innermost function that runs has returned (see \\return), which ends the loops in it
		bool functionReturned();
		bool takeContinue();
		bool takeBreak();
		// the arguments of the function the lines are in (for $.traverse), and whether they are in a function
		std::vector<std::string> loopItemsOfArgs(bool& inFunction);
		// a loop runs its lines (traverse, see traverseList()), for \break and \continue
		void enterLoop();
		void leaveLoop();
		// $.traverse { lines } in a function, which runs the lines for every argument of the function, as \list.traverse for a list
		CmdOutput traverseArgs(const std::vector<std::string>& tokens, int lineNum, int numLines);
		bool traverseOverArgs{};
		std::vector<std::string> traverseArgItems;

		// functions (\function): their indexes by their names (the Function objects are in SharedData)
		std::map<std::string, int> functionIndexes;
		bool storingFunction{};
		// index of the function whose body is being stored, used only by the main thread
		// kept separate from lastFunctionIndex, which is also set when a function is called from the sequencer thread
		int storingFunctionIndex{};
		// the line number of the \function line of the function being stored, from which the lines of its body are counted
		int storingFunctionLine{};
		// the curly bracket depth while storing a function body, the function's own brackets included
		int functionBodyDepth{};
		int lastFunctionIndex{};
		// the function set with .onrelease of a function that \func.unbind has just unbound, which isFunction() runs, or -1
		int onReleaseFuncNdx = -1;

		// the state of parsing bars (\bar), loops (\loop), and bars defined together (\bars)
		// whether there was an error in a bar, so that its melodic lines are not stored
		bool barError{};
		bool parsingBar{};
		bool parsingBars{};
		// a bar or a loop that is defined again (see cmdBar() and cmdLoop()), which keeps its index, so that the loops that include it
		// still do: while it is parsed, it is the bar or loop that is being defined (see getLastLoopIndex()), and -1 otherwise
		int redefiningIndex = -1;
		// the text of a bar that is defined again, which is parsed again if its new definition has an error, so it stays as it was
		// without showing messages at the lines of the editor, which it doesn't come from (restoringBar)
		std::string redefiningOldText;
		bool restoringBar = false;
		// the meter and tempo the bar had, which its old text is parsed with, as a bar without \time or \tempo takes them
		// from the bar before it, which may have changed since (see storeNewBar())
		struct BarTiming {
			int numerator, denominator, numBeats;
			double tempoMs;
			int BPMTempi;
			int BPMMultiplier;
			bool beatAtDifferentThanDivisor;
			std::vector<int> beatAtValues;
			int tempoBaseForScore;
			bool BPMDisplayHasDot;
			double tempo;
			uint64_t PPQNPerUs;
		};
		BarTiming redefiningOldTiming;
		// whether a bar or loop is in the loop the sequencer plays, so it can't be defined again (it can when it doesn't play)
		bool inPlayingLoop(int index);
		bool parsingLoop{};
		// the name of a \bars definition, until it is stored as a loop
		std::string barsName;
		// a counter of the instruments parsed, for first bars that are not complete
		int numInstsParsed{};
		// the loop command sent to connected score parts
		std::string lastLoopCommand;
		// the name of the bars of \bars, and the counter of its passes, one for every bar
		std::string multiBarsName;
		// a \bars that is defined again (see cmdBars()): the number of its bars, which it must keep, so that they keep their indexes
		// one after the other (which the score needs, e.g. for slurs from one to the next), 0 if none is, and its text as it was
		// which is parsed again if its new definition has an error, so that it stays as it was (see parseLines())
		int redefiningBarsCount = 0;
		std::string redefiningBarsOldText;
		// the text every \bars was defined with, by its name (without the backslash)
		std::map<std::string, std::string> barsTexts;
		// the number of bars of a \bars by its name, if its loop is still the loop of its bars, or 0
		int barsSetCount(const std::string& name);
		int barsIterCounter{};
		// whether all the instruments of \bars have the same number of bars, and that number
		bool numBarsToParseSet{};
		int numBarsToParse{};
		// the number of bars defined by a \time, \tempo or \beatat with more than one value separated by |, inside \bars
		// 0 if there is none, and the command that defined it, for error messages
		int barsCmdNumBars{};
		std::string barsCmdName;
		int firstInstForBarsIndex{};
		bool firstInstForBarsSet{};

		// instruments (the Instrument objects are in SharedData)
		// groups of instruments (\group), by their names
		std::map<std::string, std::vector<std::string>> instGroups;
		// instruments merged to one staff with \merge, the first of each is the instrument whose staff they are drawn on (the host)
		// and the others are its voices, which are drawn on it (see applyMergeLayout())
		std::vector<std::vector<int>> mergeGroups;
		// the settings of \notedur and \accoffset, so that instruments created after these commands get them too
		// (each key of noteDurSettings is a \notedur method, e.g. staccato, and its value the duration as a fraction)
		std::map<std::string, float> noteDurSettings;
		bool accOffsetSet = false;
		float accOffsetCoef = 0;
		// the instrument whose line is parsed last, and the number of instruments
		std::string lastInstrument;
		int lastInstrumentIndex{};
		int tempNumInstruments{};
		// a warning of a command in a melodic line, which parseMelodicLine() returns if the line has no errors
		std::string melodicLineWarning;
		// the names of the notes, for parsing melodic lines
		char noteChars[8]{};
		// adding a natural after the same note with an accidental only in the same octave (\score.correct onoctave), or in any
		bool correctOnSameOctaveOnly{};
		// the duration of a step of the step sequencer and of the x - notation of rhythm staffs (\score.seqres)
		int seqResolution{};
		// dynamics from LilyPond notation (ppp to fff) as indexes, and as MIDI velocities, with a default 0 key mapped to 72
		std::vector<int> scoreDynamics = {-9, -6, -3, -1, 1, 3, 6, 9};
		std::map<int, int> mappedScoreDynamics = {{-9, 16}, {-6, 32}, {-3, 48}, {-1, 64}, {0, 72}, {1, 80}, {3, 96}, {6, 112}, {9, 127}};

		// the names of the commands of LiveLily (e.g. \merge), which can't be used as names of bars, loops, functions, lists
		// variables, instruments, groups, or OSC clients and servers, as these are called by their name with a backslash
		std::set<std::string> reservedNames;

		// input and output, through the interfaces of the platform (see midi.h, osc.h, serial.h)
		// the MIDI output, for the parser and the sequencer
		std::unique_ptr<MidiOutput> midi = makeMidiOutput();
		// the MIDI input, whose ports are opened with \openmidiport or \openinmidiport (e.g. for \score.follow)
		std::unique_ptr<MidiInput> midiIn = makeMidiInput();
		// the names of the MIDI in ports, as \listmidiports lists them
		std::vector<std::string> midiInPorts;
		// the notes played into a channel of the audio input, which \score.follow can follow (see note_detector.h)
		AudioNoteInput noteInput;
		// whether the audio stream has the input channels (\inchannels), which following the audio input opens (see openAudioInput())
		bool audioInputOn = false;
		void openAudioInput();
		// test mode, where the audio input is played by the test file, not by the audio stream (see test_run.cpp)
		bool testMode = false;
		// OSC clients and servers (\oscclient, \oscserver), by their names, and the functions mapped to the addresses of servers
		std::map<std::string, std::shared_ptr<OscSender>> oscClients;
		std::map<std::string, std::shared_ptr<OscReceiver>> oscServers;
		std::map<std::string, std::vector<std::pair<std::string, std::string>>> oscServerFuncs;
		// the receiver of OSC messages to LiveLily itself (e.g. of the maestro, or keys typed in another LiveLily)
		std::shared_ptr<OscReceiver> oscReceiver = makeOscReceiver();
		bool oscReceiverIsSet{};
		// the serial port, and the serial devices as \listserialports listed them last, which \openserialport opens by their number
		std::unique_ptr<SerialPort> serial = makeSerialPort();
		std::vector<SerialDevice> serialDeviceList;
		bool serialPortOpen{};

		// score parts on other computers (\instname.sendto)
		// the IP and port of every instrument, so that instruments that send to the same server get the generic messages once
		std::map<int, std::pair<std::string, int>> instrumentOSCHostPorts;
		// time to wait for a positive/negative response from a server
		uint64_t scorePartResponseTime{};
		// pairs of instrument and bar where a score part client had an error receiving the data of the bar
		std::vector<std::pair<int, int>> scorePartErrors;
		// how many times a loop is called, by its index, in case some score parts haven't received the data of a bar correctly
		std::map<int, int> partsReceivedOKCounters;
		// sending the data of the bars of \bars to score parts, one at each frame
		bool waitToSendBarDataToParts{};
		bool sendBarDataToPartsBool{};
		int sendBarDataToPartsCounter{};
		int barDataOKFromPartsCounter{};
		int numScorePartSenders{};
		bool checkIfAllPartsReceivedBarData{};
		uint64_t sendBarDataToPartsTimeStamp{};

		// controlling LiveLily with an accelerometer (\maestro)
		std::string maestroAddress;
		std::string maestroToggleAddress;
		std::string maestroLevareAddress;
		int maestroValNdx{};
		bool maestroToggleSet{};
		bool receivingMaestro{};
		bool maestroInitialized{};
		int maestroBeatsIn{};
		unsigned long maestroTimeStamp{};
		float maestroValThresh{};
		std::vector<float> maestroVec;

		// Python (pyo) and audio
		bool pyoSet{};
		// the audio stream for pyo and the click track (see audio.h), and whether it has been set up (see startSoundStream())
		// with the callback of its samples, which the front end sets (it copies the output for the oscilloscope)
		AudioCallback* audioCallback = nullptr;
		std::unique_ptr<AudioStream> audioStream = makeAudioStream();
		// the overall volume of LiveLily, from 0 to 1 (see \score.volume), which the audio output applies to all it plays (see App::onAudioOut()):
		// pyo (the stacks of the instruments, and the objects of the Python panes), the SoundFonts, and the click track, after the limiter
		std::atomic<float> volume{1.0f};
		bool soundStreamSet = false;
		// \samplerate, \buffersize, \inchannels, \outchannels, and the devices of \setaudiodev, \setinaudiodev and \setoutaudiodev
		int sampleRate{};
		int bufferSize{};
		int inChannels{};
		int outChannels{};
		AudioDevice inSoundDevice;
		AudioDevice outSoundDevice;
		bool inSoundDeviceSet{};
		bool outSoundDeviceSet{};
};

#endif
