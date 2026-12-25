# How to add commands to LiveLily

LiveLily's language has two kinds of things to add:

- a **command**, e.g. `\numinsts` or `\clicktrack on`, possibly with methods, e.g. `\clicktrack.volume 0.5`;
- a **method of an instrument**, e.g. `\violin.brightness 80`.

Both are parsed by the `Session` (`src/parser.cpp`, `src/session.cpp`), with no user interface involved, so a new command
also works in the headless runner, in the tests, and in LiveLily-part, which runs LiveLily's own `Session`.

Every line starts with a command, which takes no argument, one argument, several in curly brackets, or a first argument
followed by the rest in curly brackets. Methods are attached with a dot.

## Adding a command

### 1. Write its handler

In `src/parser.cpp`, write a `cmd...()` function, named after the command, next to the others:

```cpp
//--------------------------------------------------------------
CmdOutput Session::cmdNumloops(CmdInput& cmdInput, int lineNum, int numLines)
{
	if (cmdInput.inputVec.size() > 1) return genError("\\numloops takes no arguments");
	return genOutput(std::to_string(sharedData.loopsIndexes.size()));
}
```

(`\numloops` is an example; it doesn't exist.)

What the handler gets, in `CmdInput`:

- `inputVec`: the command as written, `inputVec[0]` (e.g. `\numloops`, or `\clicktrack.volume` with a method), followed by its arguments,
  already evaluated unless the command is `raw` (see step 2). Curly brackets are tokens of their own, `{` and `}`.
- `isMainCmd`: true if the command starts the line, false if it is inside another line (e.g. `\print \numloops`).
  A command that only makes sense on its own refuses the second case, as `\print` does.

What it returns, a `CmdOutput`, made with one of these:

| Helper | Meaning |
| --- | --- |
| `CmdOutput()` | done, nothing to say |
| `genNote(text)` | a note, shown under the line (e.g. the result of a list) |
| `genWarning(text)` | a warning; the line still counts as run |
| `genError(text)` | an error of the command itself (its arguments, its place); the line is marked and the rest of what runs stops |
| `genErrorAt(cause, text)` | an error caused by something written after the command (a value, a name, a method), which is highlighted |
| `genOutput(value)` | a value (one string or a vector), which replaces the command when it is inside another line, e.g. `\print \numloops` prints its number |

Write the error messages so that they tell the user what the command takes, e.g.
`"\\clicktrack takes one argument only, \"on\" or \"off\""`, and check every argument: its count, whether it is a number
(`isNumber()`, `isFloat()` in `src/utils.h`), and its bounds. An error of an argument names it as its cause, e.g.
`genErrorAt(cmdInput.inputVec[1], "the volume must be between 0 and 1, not " + cmdInput.inputVec[1])`, which the editor
highlights. [errors.md](errors.md) has the rules of errors, and the shapes of their messages.

### 2. Declare it

In `src/session.h`, with the other handlers (after `CommandHandler commandHandler(const std::string& name);`):

```cpp
		CmdOutput cmdNumloops(CmdInput& cmdInput, int lineNum, int numLines);
```

### 3. Register it

Add one line to `commandTable()` in `src/parser.cpp`, in the group it belongs to:

```cpp
		{"\\numloops", {&Session::cmdNumloops, {ArgsMode::values, true}}},
```

The entry is `{handler, {mode, takesNothing, takesRest, shape, evaluatesName, quotedStrings}, takesMethods}` (the fields after the mode are optional, false or any by default):

For example, from `commandTable()`:

```cpp
		{"\\print", {&Session::cmdPrint, {ArgsMode::values}}},                // values, nothing set to true
		{"\\bar", {&Session::cmdBar, {ArgsMode::raw, false, false, ArgsShape::any, true}}}, // raw, evaluatesName is true
		{"\\mousex", {&Session::cmdMousex, {ArgsMode::values, true}}},        // takesNothing is true
		{"\\all", {&Session::cmdAll, {ArgsMode::values, true}}},              // takesNothing is true
		{"\\clicktrack", {&Session::cmdClicktrack, {ArgsMode::values}, true}}, // takesMethods is true (outside the inner brackets)
		{"\\insts", {&Session::cmdInsts, {ArgsMode::raw}, true}},             // raw, and takesMethods is true
```

The inner brackets are the `CommandSpec` (mode, takesNothing, takesRest, shape, evaluatesName, quotedStrings), and `takesMethods` comes after them.

- **mode**, how the arguments arrive (see `CommandSpec` in `src/session.h`):
  - `ArgsMode::values`: all evaluated before the handler runs, so `\mycmd \rand 1 4` gets a number. Most commands are this.
    A name that has no value of its own (an instrument, a group, an OSC client or server, and `\all`) stands for itself
    inside a line, as a variable stands for its value, so `\mute \violin \viola` gets the two names, and
    `\mute \random {\violin \viola}` one of them. A command that takes instrument names needs nothing else.
    The arguments of a command follow one rule everywhere: one argument (a value, a name, or a command with its own arguments),
    the items in curly brackets, or one argument followed by curly brackets, whose curly brackets only group and are dropped
    (`evaluateTokens()` inside a line, `Session::takeLineArgs()` at its start, using `expressionEnd()`). The one exception is a
    line written without curly brackets, whose command takes all of it (`\print "foo" "bar"`, `CmdInput::writtenWithoutBrackets`);
    in a line with them, anything after the arguments is an error (`\print {1 2} 3`). A command that takes the rest takes
    everything after it, and `$[x]` is one token (see `argIndexValue()`). A command with a shape checks its curly brackets
    itself (see `checkArgsShape()`), and `\var` and `\x.set` take their value by the same rule.
  - `ArgsMode::raw`: as written; the handler evaluates what it needs with `evalArgs()`. For definitions that store their lines,
    such as `\bar`, `\loop` and `\function`, and for arguments that are evaluated later, every time they are used.
- **takesNothing**: `true` if the command takes no arguments. Inside a line it takes nothing written after it, which stays in
  the line after its output (`\print \mousex \mousey`, `\print \mousex 3`, and `\all`, whose handler returns its own name),
  and empty curly brackets after it are dropped, as none (`\print \mousex {} 3`). A command whose arguments are optional
  (e.g. `\tablename.dur`, which gives the length without one) leaves it `false`: it takes the next token or curly brackets
  as any command does, and empty curly brackets are none of them (`\add {\wave.dur {} 50}`).
- **evaluatesName**: `true` for a raw command that defines a name, which is its first argument (`\bar`, `\bars`, `\loop`,
  `\function`, `\list`). Written without a backslash, the name is as written; written with one, it is one expression (a variable,
  or a command with its argument and curly brackets), evaluated once, before the handler runs, whose value is the name
  (`\bar \n {...}`, `\bar \add {\n 1} {...}`, see `Session::evaluateName()`). The rest stays raw. A command with values gets
  its name evaluated anyway, so it doesn't need this.
- **quotedStrings**: `true` for a command whose strings must be written in double quotes (`\print`): a word written among
  its own arguments that is not a number, a string, a name, or a command is an error (`\print foo`), while what names,
  commands, the arguments of a function, and the items of a traverse give is taken as it is (see `checkQuotedStrings()`).
- **takesMethods**: `true` if the command has methods, e.g. `\insts.init`. The handler then also gets `\insts.init` etc., see below.

Two names can share a handler (`\tuplet` and `\tup`), which tells them apart by `inputVec[0]`.

This one line also does the following, with nothing else to write (see `Session::setup()` in `src/session_setup.cpp`):

- the command is coloured in the editor (fuchsia);
- it is offered by autocompletion;
- its name is reserved, so no instrument, bar, loop, function or other name can take it.

### 4. If it has methods

With `takesMethods` set, the handler receives the command with its method, e.g. `\clicktrack.volume`, and reads the method itself,
as `cmdClicktrack()` does:

```cpp
	std::string method = cmdInput.inputVec[0].substr(cmdInput.inputVec[0].find('.') + 1);
	if (method == "volume") { ... }
	else return genErrorAt(method, method + ": unknown method of \\clicktrack");
```

Then:

- **completion**: add the methods to `commandMethods` in `Workspace::getMethodCompletions()` (`src/workspace_editors.cpp`),
  e.g. `{"\\clicktrack", {"tune", "volume"}}`;
- **colour**: add each method to `commandsMap` in `Session::setup()` (`src/session_setup.cpp`), violet for methods
  and sky blue for the words they take as arguments:

  ```cpp
  	commandsMap[livelily]['v']["volume"] = Colors::violet;
  ```

  The key is the word's first character. The map colours a word wherever it appears, so a word added here also colours
  an instrument or bar of the same name (as `bass`, `left` and `right` do). The words without a backslash are also offered
  by autocompletion as arguments (`Workspace::getArgumentCompletions()`), so a word a command or method takes as an argument
  (e.g. `every` and `times` of `\myfunc.bind`) is coloured and completed with this one line.

### 5. Help file (optional)

`\help mycmd` opens `resources/help/mycmd-help.lyv`. Add one in the style of the others, e.g. `resources/help/instorder-help.lyv`.

## The modes of the methods of names

The names defined in a session (instruments, groups, bars and loops, lists, functions, variables, OSC clients and servers)
are not in `commandTable()`, and the modes of their methods are in `methodSpecs` (`src/session.h`), by the kind of the name
and the method: `""` for the name without a method, and `"*"` for any method that has no line of its own. E.g. the methods of
functions are raw (`\myfunc.setargs` stores its arguments as written, and arguments are passed to the body as written), but
`bind` takes values, so that `\myfunc.bind \random {\violin beat}` gets an evaluated name:

```cpp
			{{NameKind::function, "*"}, {ArgsMode::raw}}, {{NameKind::function, "bind"}, {ArgsMode::values}},
```

A new method of a name needs a line here only if its mode differs from the one of `"*"` for its kind.

## Adding a method of an instrument

Instrument methods (`\violin.size 12`) are not in `commandTable()`. They are a chain of `else if` branches on `commands[1]`
in `Session::isInstrument()` (`src/parser.cpp`). Here `commands[0]` is the instrument's name, `commands[1]` the method,
and the arguments follow; `lastInstrumentIndex` is the instrument's index in `sharedData.instruments`.

### 1. Add a branch

Copy the shape of an existing branch, e.g. `brightness`:

```cpp
				else if (commands[1].compare("mymethod") == 0) {
					if (!hasDot) {
						return std::make_pair(instrumentExists, genError("\"mymethod\" is a method, must be concatenated to instrument name with a dot"));
					}
					if (commands.size() != 3) {
						return std::make_pair(instrumentExists, genError("\"mymethod\" takes one argument, ..."));
					}
					...
				}
```

Every return is a pair of `instrumentExists` and the `CmdOutput`. Falling out of the branch is success.

If the instrument's state grows, add the field to `Instrument` (`src/instrument.h`), with a comment and a default.

### 2. List its name

Add the name to `Session::instrumentMethodNames()` (`src/session.cpp`). This list:

- gives the methods to autocompletion, for instruments and groups;
- keeps the stages of a Pyo stack (`\violin.ugen ...`) from taking a method's name.

### 3. Colour it

Add it to `commandsMap` in `Session::setup()` (`src/session_setup.cpp`), violet, and any fixed words it takes as arguments
in sky blue (e.g. `on`, `off`).

### 4. If LiveLily-part needs it

A method that sets something in the part (e.g. `brightness`, `size`, `numbars`) is sent to it as an OSC message,
through the instrument's `scorePartSender`, after checking that the instrument has a part (`sendToPart`):

```cpp
					OscMessage m;
					m.setAddress("/brightness");
					m.addIntArg(percent);
					sharedData.instruments[lastInstrumentIndex].scorePartSender->send(m);
```

A method that the part runs and answers (its audio and click track, e.g. `\violin.volume 0.5`) is sent as a line of LiveLily
with `askPart(lastInstrumentIndex, line)`, which waits for the part's note, warning or error and returns it.

On the part's side, handle the new message in `PartApp::handle()` (`app/part_app.cpp` in LiveLily-part).
Commit LiveLily first, then the part with its `GIT_TAG` (in its `CMakeLists.txt`) set to LiveLily's new commit,
and push in the same order.

## Testing

1. Build: `cmake --build build -j2`.
2. Try the command in test mode, with a `.lyv` file of the right uses and of every error, which prints what each line answers:

   ```
   bin/livelily_headless --test mytest.lyv --out mytest.dump
   grep -E "error|warning|note" mytest.dump
   ```

3. Check that nothing else changed: `tests/snapshots.sh check` (or `ctest --test-dir build`).
   A difference that is intended, such as a new colour, is saved with `tests/snapshots.sh save`.
4. To keep a test, put its `.lyv` in `tests/private/lyv` and save its snapshot with `tests/snapshots.sh save`.
   CTest runs every test file that has a snapshot. The test files and snapshots are kept in the private repository
   `tests/private`, never in LiveLily's.
5. Try it live in the app, including the colours and autocompletion.

## Checklist

For a command:

- [ ] `cmd...()` in `src/parser.cpp`
- [ ] its declaration in `src/session.h`
- [ ] its line in `commandTable()`
- [ ] with methods: `commandMethods` in `src/workspace_editors.cpp`, and their colours in `src/session_setup.cpp`
- [ ] words it takes as arguments: their colours in `src/session_setup.cpp` (which also completes them)
- [ ] its errors, as [errors.md](errors.md) says, with a line for each in `error_types_test.lyv`
- [ ] a help file, if useful
- [ ] tests

For a method of an instrument:

- [ ] its branch in `Session::isInstrument()`
- [ ] its name in `Session::instrumentMethodNames()`
- [ ] a line in `methodSpecs` (`src/session.h`), if its arguments aren't evaluated as values
- [ ] its colour (and its arguments') in `src/session_setup.cpp`
- [ ] for the part: the OSC message, its handling in LiveLily-part, and the `GIT_TAG`
- [ ] tests
