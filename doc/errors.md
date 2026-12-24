# Errors in LiveLily

This is how LiveLily reports what is wrong with a line of code, and the rules a command follows to report it, so that
every error looks and behaves the same. For adding commands in general, see [how_to_add_commands.md](how_to_add_commands.md).

## Contents

- [What the user sees](#what-the-user-sees)
- [How an error travels](#how-an-error-travels)
- [The cause of an error](#the-cause-of-an-error)
- [The shapes of the messages](#the-shapes-of-the-messages)
- [Melodic lines](#melodic-lines)
- [What the editor does on its own](#what-the-editor-does-on-its-own)
- [Testing errors](#testing-errors)
- [Checklist](#checklist)

## What the user sees

A line with an error turns red, its message is shown below the panes, and the characters of the line that cause the
error (e.g. a wrong value, an unknown method, a file that can't be found) are highlighted in the colour of the
selection, on top of the red line. A warning turns the line orange, and a note (e.g. what `\print` prints) is only shown.

## How an error travels

Every handler of a command returns a `CmdOutput`, made with one of these helpers:

| Helper | Meaning |
| --- | --- |
| `genError(message)` | an error of the command itself (see [The cause of an error](#the-cause-of-an-error)) |
| `genErrorAt(cause, message)` | an error caused by something written after the command, which the editor highlights |
| `genWarning(message)` | a warning; the line still counts as run |
| `genNote(message)` | a note, shown under the line |

A line is evaluated from right to left (`Session::evaluateTokens()`), so the command inside another runs first, and when
it returns an error, the error goes up through the commands around it, unchanged. The line shows the first error of
the lines that run together (`Session::parseLines()`).

Code that is not in the line gives its error to a line that is:

| Where the code is | Where its error is shown |
| --- | --- |
| the body of a function | at the line of the body, if its definition is in a pane, and at the line that calls it |
| a function bound to keys, or mapped to OSC messages | at the line where it is defined |
| an imported file (`\import`, `\from`) | at the line of `\import`, as `file.lyv, line N: message` |
| the code of `\eval` | at the line of `\eval` |
| a bar defined again with an error | the bar goes back to what it was, and the error is shown at its line |

## The cause of an error

Every error has a cause, the characters of the line that the editor highlights, and the parser names it, so that the
editor doesn't have to guess it from the message. There are two kinds of errors, and the helper says which:

1. **The command itself is wrong**: it has too few or too many arguments, it is in the wrong place (e.g. `\break`
   outside a loop), or the session doesn't allow it (e.g. `\insts.init` a second time). Use `genError()`. The cause is
   the command, which the parser knows, so the editor highlights it (and nothing, if the command is the only word of its
   line).

   ```cpp
   if (cmdInput.inputVec.size() != 2) return genError("\\tune takes one argument, the tuning frequency");
   ```

2. **Something written after the command is wrong**: a value, a name, a method, a file. Use `genErrorAt()`, with the
   cause as it is written in the line (an argument as the handler gets it, a name without the backslash that the session
   adds to it, a method without its command):

   ```cpp
   if (midiTune <= 0) return genErrorAt(cmdInput.inputVec[1], "tuning frequency must be positive, not " + cmdInput.inputVec[1]);
   if (method != "gain") return genErrorAt(method, method + ": unknown method of \\sndfont");
   ```

   If the cause is not in the line as it is given (e.g. it is the value of a variable, as in `\x.sub "a"` where `\x`
   holds a number), the editor highlights the command instead, so the cause can always be the value the handler checks.

The cause of the innermost command that gives an error is kept: the commands around it return its error, so their own
causes don't replace it. Code that is not a handler can set the cause directly, with `errorCause` in `src/parser.cpp`,
which `genErrorAt()` sets (e.g. `nameTakenError()`, which many commands use, names the name that is taken).

Names are checked by `checkNameAvailability()` and `nameTakenError()`, which name the name as the cause, so a command
that defines a name gets this for free.

### Where the cause is

The same text can be written more than once in a line (`\print {\mtol 300 \mtol 300}`), and a value can be computed
(`\mtol \x`, where `\x` holds 300), so the cause is found by where the parser read it, not by its text. Every token keeps
its place in the line (`TokenPos`, from `tokenizeLine()`), through `evaluateTokens()` and `evalArgs()`, and a value a command
gives takes the place of that command. When an error comes, `setErrorTarget()` takes, from the tokens of the command that
runs: the cause where it is written among its arguments, or the command that gave it, if it is a computed value (the `\x`
above), or the cause written after the command, if it is a part of a token (the method of `\score.nomethod`), and with no
cause, the command itself. The editor gets the text and which of its occurrences in the line it is (as the line it shows
has its indentation and its comment), and uses it when it finds it there; otherwise, e.g. in the line that calls a function
whose body has the error, it searches for the cause as before. A handler needs nothing for this, `genErrorAt()` does it.

## The shapes of the messages

A message tells what is wrong and what is right, in one of four shapes:

| Shape | Use | Example |
| --- | --- | --- |
| `cause: what is wrong` | something unknown, or of the wrong kind | `nomethod: unknown method of \score`, `\nothere: unknown command`, `x: the x - notation is only for rhythm staffs` |
| `what must be what, not value` | a value out of its rules | `the MIDI channel must be between 1 and 16, not 20` |
| `command takes what, e.g. example` | the arguments of a command | `\eval takes code in a string, e.g. \eval "\print 1"` |
| `command must be where` | the place of a command | `\break must be inside \repeat or traverse` |

Write the cause in the message too, as the user reads the message below the panes, where the line is not shown, and
give an example after `e.g.` where it helps. Messages are lowercase, without a full stop.

## Melodic lines

The lines of a bar are not commands, but notes (`Session::parseMelodicLine()`), whose errors are returned as
`std::make_pair(3, message)`. The token the parser reads when the error comes is the cause, which the parser keeps
(`melodicToken`), so a message about a note doesn't need to name it for the editor. Errors whose cause is another token
set `errorCause` (e.g. the note that a beam can't have), and errors of the whole bar, such as `durations sum is less
than bar duration`, have no cause (`errorCause` is `"\x02"`), as no character of the line is wrong.

## What the editor does on its own

A few errors have no word of the line to name, so the editor finds their cause from the line itself
(`Editor::setErrorSpan()` and `Editor::bracketErrorSpan()` in `src/editor.cpp`):

- a line of one word (e.g. `\break`) highlights nothing more, unless the cause is a part of the word (the method of
  `\score.nomethod`);
- a bracket that is not balanced (`brackets are not balanced`, and an unmatched curly bracket of a definition)
  highlights the bracket;
- a beam inside another beam, and a beam of one note, highlight their brackets;
- `$[...]` is highlighted up to its closing bracket;
- an error of the code of `\eval` highlights the argument of `\eval`.

The editor doesn't read the words of a message, so a message can be changed without changing what is highlighted.
Where the parser gives no place for the cause (see [Where the cause is](#where-the-cause-is)), the editor searches the
line for it, after the command that gave the error.

## Testing errors

The test dumps write the highlight of every error after its message, e.g.

```
line 14 error: tuning frequency must be positive, not -3 [highlights -3 at 6]
```

`tests/private/lyv/error_types_test.lyv` has one error of every kind in a line, and is the place to add a line for a new
error, and `highlight_columns_test.lyv` has causes written more than once and computed values. Run it in test mode and read its errors:

```
bin/livelily_headless --test ../tests/private/lyv/error_types_test.lyv --out /tmp/errors.dump
grep " error" /tmp/errors.dump
```

## Checklist

For every error of a new command:

- [ ] `genError()` if the command itself is wrong, `genErrorAt()` with the cause as it is written if something after it is
- [ ] a message in one of the four shapes, with the cause in it
- [ ] a line in `error_types_test.lyv`, whose highlight is what the user should look at
