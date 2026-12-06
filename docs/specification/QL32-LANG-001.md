# QL/32 BASIC language specification

**Document ID:** QL32-LANG-001  
**Version:** 0.7 (M1 language contract)
**Status:** Approved profile; M1 acceptance complete on Linux; source inclusion, GOTO, module constants, and module options implemented and host-tested

Application language additions are specified in [QL32-LANG-002](QL32-LANG-002-application-features.md): conditional named `REPeat` using `WHILE`/`UNTIL`, statement `TRAP` and `RAISE`, millisecond `INKEY`/`INKEY$`, and bounded directory channels with `DIRINFO`/`DIRINFO$`. Their portable implementation is available; embedded runtime acceptance remains a separate gate.
**Sources:** [reference index](../reference/README.md), [language decision](../decisions/ADR-002-language-profile.md)

## 1. Language profile

QL/32 BASIC is an interactive, structured, case-insensitive dialect based primarily on SMSQ/E SBASIC. Psion OPL inspires managed UI, not the core grammar. Complete source compatibility with either language is not promised.

Toolkit II is treated as a near-standard SuperBASIC extension: it added substantial facilities planned for the QL but absent from the rushed initial release. QL/32 may draw on those features as compatibility references, while identifying toolkit-derived behavior separately from original QL ROM behavior.

Compatibility labels apply per command: **S** = syntax and behavior verified against a cited SuperBASIC/SMSQ/E or named toolkit reference and tests; **Q** = QL/32 difference or QL-inspired command; **P** = Psion-inspired UI; **N** = new native API; **X** = unsupported. Historical spelling alone never earns S. All mappings here are candidates until tests pass.

M1 is delivered in executable slices. The first slice is expressions, assignments, variables, and `PRINT`; the full M1 set includes block control flow, procedures, functions, and arrays.

## 2. Source format and tokens

- Source is UTF-8 text, normally stored as `.bas`.
- Keywords and identifiers are case-insensitive. Recognized keywords are stored in canonical form for `LIST`; user identifiers retain their entered spelling.
- Decimal line numbers are optional. Newline ends a source line; colon separates statements on the same line.
- Whitespace outside strings separates tokens. Strings use double quotes; two consecutive double quotes represent one embedded double quote.
- `REMark`, its minimum abbreviation `REM`, and an apostrophe outside a string start a comment that continues to the end of that source line. Apostrophe is a QL/32 alias.
- Proposed M1 identifier subset: ASCII letter followed by ASCII letters, digits, or underscores, optionally ending in `%` or `$`. Wider Unicode identifiers are deferred.
- Decimal integer and floating literals are in scope. Historical hex/binary notation awaits reference checks.
- Diagnostics report the BASIC line number when source uses numbered lines, with
  the source column. Unnumbered source reports its physical line number. Lexical,
  syntax, and runtime failures never execute partial bytecode.

### 2.1 SuperBASIC keyword abbreviations

The mixed-case spelling in the SuperBASIC reference encodes an abbreviation:
uppercase letters are mandatory, lowercase letters may be omitted. Matching is
case-insensitive; the capitalization in the manual describes the rule, not how
the programmer must type it. Thus `DEF FN` means `DEFine FuNction`,
`DEF PROC` means `DEFine PROCedure`, `REP` means `REPeat`, and
`REM` means `REMark`. The [original QL user guide](../reference/README.md)
also says recognized keywords are reproduced in full.

QL/32 normalizes recognized abbreviated keywords to their canonical mixed-case
spelling when storing/listing a numbered program. For example, entering
`10 def fn Square(x)` shall list as
`10 DEFine FuNction Square(x)`. Keyword resolution uses a table of canonical
spellings and mandatory letters, rather than a blanket prefix rule: `FN`
matches `FuNction` even though it is not a contiguous prefix. The full spelling
also matches. Intermediate omissions of lowercase letters are accepted when
they preserve order and satisfy the mandatory-letter sequence. If more than
one registered spelling matches, tokenization reports an ambiguous keyword.
Intermediate spellings and collision handling are QL/32 rules until checked
against a live SMSQ/E interpreter.

Expansion applies to keyword tokens in code, not text inside strings or
comments, nor to longer user identifiers. The current keyword table implements
the profile for the supported M1 keyword set. Conformance tests cover `DEF FN`,
`RET`, mixed case, and canonical `LIST` output; remaining spellings still need
coverage against the complete keyword table.

### 2.2 Source inclusion

`INCLUDE "relative/path.bas"` is a QL/32 source directive processed before
tokenization. It must appear in the module preamble, before executable module
code and outside procedure bodies; blank lines, comments, `CONST` and `OPTION`
lines may precede it. `CONST` and `OPTION` may also follow definitions (such as
an included body) but never executable code; a definition compiled before a
`CONST` does not see that constant.
Included files may contain more preamble includes and BASIC procedure/function
definitions. Those definitions are textually inserted into the including
module and can be called like local definitions. QL/32-specific path rules
(SMSQ/E has no `INCLUDE` directive):

- A relative path resolves against the directory and drive of the containing
  file. The initial source's file is the one given to `TASK`, or the last
  `LOAD`ed file when the program is run with `RUN`; `FFS:/showcase.bas` that
  includes `"gt-layout.bas"` reads `FFS:/gt-layout.bas`, and `SDC:` likewise.
- A path with a drive prefix (`"FFS:/lib/x.bas"`, `"SDC:/x.bas"`; the drive name
  is case-insensitive) names that drive explicitly, whatever the containing file's
  drive.
- `..` never leaves the drive root; such paths are rejected, as are paths that
  start with `/` or `\` but name no drive.
- A source with no known file (typed lines, or a bare `RUN` of a program that was
  not loaded) has no drive, so relative paths resolve on the platform's default
  storage drive. `CD` does not affect `INCLUDE`.

Each file is expanded once per module: a second `INCLUDE` of the same
normalized path (diamond or repeated includes) is skipped, so shared libraries and
`ql32.inc` can be included by several files (QL/32-specific, ADR-012). A cycle is
still an error.

Expansion is recursive, rejects cycles, limits nesting to 16 files and
expanded source to 64 KiB, and uses the platform storage service. A numbered
program may place an `INCLUDE` directive on a line before its executable
statements. The directive's line number is removed during expansion. Diagnostics
for included code currently refer to line numbers in the expanded source.

This borrows OPL32's quoted `INCLUDE` spelling, module-preamble placement, and
textual expansion. OPL32 headers declare constants and procedure prototypes and
do not contain module procedure bodies. QL/32 supports module `CONST`
declarations in included BASIC headers; it has no `EXTERNAL` or OPX interface.
`INCLUDE` does not compile C/C++ headers or link object libraries. See the
[OPL reference notes](../reference/README.md).

QL/32 adopts the OPL-style use of a common include file for named constants and
public selectors. Prefer a small set of general operations parameterized by
those constants over adding a new keyword for each operation. Module-level
`CONST name = literal` declarations accept numeric literals (optionally signed)
or string literals. They must appear before definitions and executable code,
are case-insensitive, and are immutable compile-time values. They cannot be
reassigned, dimensioned, or used as loop variables. `ql32.inc` defines
`KChannelCount = 0`, `KChannelHandle = 1`, and `KChannelType = 2` for
`GETCHANNEL`; it also defines `KOptMathDouble = 0` and `KOptMathSingle = 1`.
For ESP32 targets it defines `KEspCpuFreq80`, `KEspCpuFreq160`, and
`KEspCpuFreq240`. Programs include it with `INCLUDE "ql32.inc"`.

`OPTION KOptMathSingle` selects binary32 numeric calculations for that source
unit; `OPTION KOptMathDouble` selects binary64. The default is DOUBLE. An
option declaration belongs at module scope before definitions and executable
code. Each option category may appear only once. It must name the corresponding
declared constant, so the common form includes `ql32.inc` first. In SINGLE mode,
numeric literals, floating-point intermediates, stored numeric results, and
`SIN`/`COS` results are rounded to binary32. `%` variables still require
signed 32-bit integral values; expressions involving them use the selected
precision. `DIV` and `MOD` retain their defined integer behavior. SINGLE has
less range and precision than the default, but uses the ESP32's accelerated
single-precision arithmetic. The setting is per compiled source unit and does
not change other BASIC tasks. It changes arithmetic precision, not the VM's
value storage size or program memory use. This option is QL/32-specific. OPL and
Annex32 use double-precision reals, and SuperBASIC uses its default
floating-point format with integer-suffixed variables; none has this
per-source switch.

`OPTION KEspCpuFreq80`, `OPTION KEspCpuFreq160`, and
`OPTION KEspCpuFreq240` request the corresponding CPU frequency in MHz on
supported ESP32 firmware. CPU frequency is a device-wide setting, not a
per-task property. The request is applied when the module starts and remains
active until another module requests a different frequency or the board
restarts; among running tasks, the most recently started module containing
this option wins. `CPUFREQ()` reports the current measured clock in MHz, or
zero when the platform cannot report it. Linux and macOS accept the frequency
declarations and ignore them, and `CPUFREQ()` returns zero there. These
features are QL/32-specific and platform-dependent.

The first slice accepts this grammar (later sections extend it):

```text
program       := module_declaration* source_line*
module_declaration := const_declaration | option_declaration
source_line   := [line_number] [statement (":" statement)*] [comment] newline
statement     := assignment | print
const_declaration := "CONST" identifier "=" (signed_number | string)
option_declaration := "OPTION" option_constant
option_constant := "KOptMathDouble" | "KOptMathSingle"
                 | "KEspCpuFreq80" | "KEspCpuFreq160" | "KEspCpuFreq240"
comment       := ("REMark" | "REM" | "'") characters_to_end_of_line
assignment    := identifier "=" expression
print         := "PRINT" ["#" expression [("," | ";")]]
                [print_style_option {"," print_style_option} ","]
                [expression (print_separator expression)* [print_separator]]
print_style_option := ("INK" | "PAPER") expression
print_separator := ";" | "!" | "," | "\\"
expression    := literal | identifier | "(" expression ")" | unary | binary
```

Typical use:

```basic
INCLUDE "ql32.inc"
OPTION KOptMathSingle
OPTION KEspCpuFreq160

x = SIN(1) + COS(1)
PRINT x
```

`OPTION` is a module declaration, not an executable statement. The declaration
is processed during compilation; no executable instruction is generated, and
the selected settings are stored as module metadata.

## 3. Values and variables

| Form | QL/32 type | Initial value | Difference |
| --- | --- | --- | --- |
| `value` | IEEE-754 binary64 | 0 | Modern representation |
| `count%` | signed 32-bit integer | 0 | 32-bit width |
| `title$` | dynamic UTF-8 string | empty | UTF-8 representation |

Implicit scalar declaration is allowed. Boolean expressions produce numeric
`1` for true and `0` for false, matching the cited SuperBASIC behavior. Any
finite numeric value other than zero is true in a condition; zero is false.
Strings are not conditions. A Boolean result is an ordinary numeric value and
can participate in later arithmetic. Native resource handles are opaque and
session-owned, never raw memory addresses. Invalid conversion, integer
overflow, division by zero, and array bounds violations are defined runtime
errors.

## 4. Expressions

M1's target operators are unary `+ - NOT`, binary `+ - * / DIV MOD ^`,
numeric comparisons, string equality/inequality, `AND OR XOR`, parentheses,
function calls, and array indexing. Approximate equality `==`,
bitwise operators, and chained comparisons are outside M1.

The math functions `SIN(angle)` and `COS(angle)` accept finite numeric angles
in radians and return binary64 results. They do not use a mutable global angle
mode; this matches common host APIs. `SQRT(x)`, `LN(x)`, `EXP(x)` and `ATAN(x)` (radians) follow the same rules; `SQRT` of a negative, `LN` of zero or a negative, and any non-finite result are errors. Under `OPTION KOptMathSingle` they round to binary32. These are QL/32-specific names (SuperBASIC uses `SQRT`, `LN`, `EXP`, `ATAN` but no conformance test is claimed) and keeps sessions independent. `INT(value)`
returns the greatest integer less than or equal to the finite numeric value,
which is useful when converting drawing positions to pixel coordinates. These
functions are available for later language slices and are not part of the M1
compatibility claim.

### Random-number functions

QL/32 provides the following random-number interface:

```basic
RND()                 REM real value in [0, 1)
RND(value)            REM real value in [0, value)
RND(low, high)        REM real value in [low, high)
RANDOMIZE seed        REM seed the current session's generator
```

For unequal bounds, the lower endpoint is included and the upper endpoint is
excluded. Thus `RND(2, 5)` may return `2`, but never `5`. Equal bounds return
that bound. `RND(low, high)` uses comma separation; the Minerva/SMSQ-style
`RND(low TO high)` spelling is not supported. `RND()` accepts an empty argument
list. `RANDOMIZE` is a statement command without parentheses and takes a finite,
nonnegative integer seed from 0 through 4294967295. RND bounds must be finite;
a one-argument bound cannot be negative, and a two-argument upper bound cannot
be less than the lower bound. A zero one-argument bound returns zero.

The generator state is per BASIC session, and `RANDOMIZE seed` resets only that
session's sequence. The generator is deterministic and intended for ordinary
BASIC programs, not cryptographic use. These semantics are QL/32-specific and
make no compatibility claim for Minerva or SMSQ/E.

`VAL(string$)` converts a complete decimal numeric value, including exponent
notation, to the selected numeric precision. Leading and trailing whitespace
is ignored; trailing nonnumeric text, expression syntax, and non-finite values
are errors. `EVAL(expression$)` compiles and evaluates one QL/32 expression at
runtime in the current session and call context, including user-defined
functions; its result must be numeric. `EVAL$(expression$)` evaluates the same
expression syntax and returns a string result unchanged, or formats a numeric
result with the normal `PRINT` number formatting. Both honor the active math
precision option. These dynamic functions are QL/32-specific and do not claim
Psion OPL compatibility.

Task messaging is QL/32-specific (ADR-014). `MSGSEND taskId, message$` appends a
message of at most 255 characters to an active task's mailbox of 16 messages;
a full mailbox or inactive task is an error. `MSGRECV$()` removes the oldest
message (`""` if none), `MSGCOUNT()` returns the queue length and `MYTASK()`
the caller's task ID. None of these block, so only the calling session is ever
affected; sessions share no variables.

`EXEC statement$` runs a restricted statement list at runtime (QL/32-specific,
ADR-013). Statements are separated by `:` and limited to assignments, `PRINT`
and command or procedure calls; control flow, `INPUT`, `KILL`, declarations
and nested `EXEC` are errors, as is a string over 255 characters. The fragment
sees globals and the calling procedure's locals; errors can be trapped.

Precedence from highest to lowest is:

| Level | Operators | Associativity |
| --- | --- | --- |
| 1 | parentheses | innermost first |
| 2 | unary `+ -` | right to left |
| 3 | `^` | left to right |
| 4 | `* / DIV MOD` | left to right |
| 5 | binary `+ -` | left to right |
| 6 | `< <= = <> >= >` | one comparison per unparenthesized expression |
| 7 | `NOT` | right to left; applies to the comparison expression to its right |
| 8 | `AND` | left to right |
| 9 | `OR XOR` | left to right |

Thus `-2^2` is `(-2)^2`, `2^3^2` is `(2^3)^2`, and
`NOT value = 0` means `NOT (value = 0)`. Parentheses can make another grouping
explicit. The table is the QL/32 precedence profile: it groups `*`, `/`,
`DIV`, and `MOD` together and groups all comparisons together, unlike the
reference's ordered precedence list. These simplifications are not class S
compatibility claims.

By default, numeric literals and unsuffixed numeric variables use binary64.
With `OPTION KOptMathSingle`, they are rounded to binary32 as they enter
calculations and after each result. Arithmetic operators require numeric
operands and do not parse strings implicitly. Binary
`+` adds two numbers or concatenates two strings; it rejects a mixed pair.
This string use of `+` is a QL/32 choice. The SuperBASIC spelling `&` is also
accepted (ADR-008): it has the additive precedence of `+`, requires two strings
and rejects numbers. String equality and inequality compare UTF-8
byte sequences exactly and are case-sensitive. Relational comparisons require
two numbers. Numeric comparison and logical operators return numeric `1` or
`0`. `NOT` and `AND`, `OR`, `XOR` accept numeric operands only; logical
operators test each operand for nonzero. `AND` and `OR` short-circuit
(QL/32-specific, ADR-004): the right operand is not evaluated, and not
type-checked, when the left operand decides the result (`0 AND ...`,
nonzero `OR ...`). `XOR` always evaluates both operands from left to right. No implicit number-to-string or string-to-number conversion occurs.
`PRINT` formats either value type directly.

`/` is binary64 division by default and binary32 in SINGLE mode; division by
zero is an error. `DIV` and `MOD` require finite, integral operands in the
Int32 range. `DIV` is floor division,
and `MOD` satisfies `x = y * (x DIV y) + (x MOD y)`; divisor zero is an error.
`DIV` also errors if its quotient is outside the Int32 range. `^` uses the
selected precision; a non-finite result, zero raised to a negative
power, or a negative base with a non-integral exponent is a runtime error.
`0^0` evaluates to `1`. Assignment to a `%` variable requires an exact
integral result in the Int32 range; it does not truncate or wrap. Assignment to
a `$` variable requires a string. These strict conversion rules are QL/32
choices where they differ from the dynamic SuperBASIC value model.

## 5. Statements and blocks

`name = expression` assigns a scalar. `PRINT` accepts a comma-separated list
of expressions and the SuperBASIC separators `;`, `!`, `,`, and `\` between
items. Semicolon adds no spacing. Exclamation inserts one space between items
when the cursor is not at the start of a line. Comma advances to the next
8-column tab stop. Backslash emits a line feed before the next item. A
trailing separator suppresses PRINT's automatic final line feed; a trailing
backslash supplies one explicitly. `PRINT` without items emits a line feed.
The Linux text stream has no device width, so `!` does not wrap and comma tabs
are fixed at eight character columns. `TO column`, channel selection, and
device-specific wrapping are deferred to display/output integration. On
graphical output, leading `INK color` and `PAPER color` options set the current
window colors before the first expression, for example
`PRINT INK 3, PAPER 6, "hello"`. Commas after the first expression retain their
normal tab-stop meaning. Graphical text defaults to 5×7 glyphs in 6×8 cells.
`LOADFONT(path$)` returns a session-owned font handle; built-in handles are
`KFontSmall`, `KFontNormal`, `KFontLarge`, `KFontTitle`, and `KFontTiny` (4×8). Handle
`KFontDefault` (0) with style 0 clears the selection and restores the platform
default for that channel. `FONT handle,style`
selects normal text output, while `GFONT handle,style` independently selects
graphical `TEXT`; both accept an optional `#channel` selector. Styles are
combinable flags: normal `0`, bold `1`, underline `2`. `UNLOADFONT handle`
releases a loaded handle but not its file, and fails while a channel uses it.
Channels may share a handle without reloading the font. `GETFONT(selector,
handle)` returns metrics using the `KFontMetric*` selectors in `ql32.inc`.
`FONT` and `GFONT` always take both a handle and a style, and `GETFONT` always takes
both a selector and a handle; a missing argument is an `incorrect argument count`
error. For example `FONT KFontTiny,0` or `FONT 5,0`, and
`w = GETFONT(KFontMetricWidth,KFontTiny)`; `FONT 5` and `GETFONT(KFontTiny)` are
invalid.
Normal output fills paper cells; graphical text draws only glyph pixels.
QFNT v2 preserves each BDF glyph’s bitmap bounds, signed offsets, and advance;
it is limited to 8,192 bytes. Printable ASCII is supported and other characters
map to `?`; Czech glyphs are not included initially.

`LOADIMAGE(path$)` opens a session-owned indexed bitmap and returns its handle.
`BLIT [#channel,] handle,x,y[,transparentIndex]` draws it into a graphics
window as a raw index copy (see below), and `UNLOADIMAGE handle` closes the reader and releases the resource.
Loaded images are limited to 2,048 pixels per side and 1 MiB of pixel data.
The QL/32-specific QIMG v2 file is uncompressed indexed-4 with an embedded
palette. Its fixed 64-byte header contains `QIMG`, version `2`, format `4`,
little-endian width, height, row stride, and 32-bit payload size in the first
16 bytes, followed by 16 RGB palette entries (48 bytes, RGB component order).
The payload stores rows from top to bottom, two pixels per byte, with the left
pixel in the high nibble. For odd widths the unused low nibble is ignored.
Pixel indexes refer to the embedded palette. `BLIT` copies the image indices
unchanged to the window (no colour mapping), so the image shows in its own
colours only when the display palette holds them. `IMAGEPALETTE handle` loads
the image palette into display entries `0..15`; `IMAGEPALETTE handle,first,count`
loads `count` entries (1..16) starting at display index `first` (image colour
`i` goes to `first+i`), which lets a program keep UI colours. `IMAGEPALETTE(handle,i)`
returns image colour `i` as the packed `0xRRGGBB` value that `PALETTE` accepts
and `IMAGECOLORS(handle)` returns the number of image palette entries (16).
`BLIT MAP [#channel,] handle,x,y[,key]` is the compatibility form: each source
colour maps to the nearest colour of the active display palette and the display
palette is not changed. `CAPABILITY("image.rawblit")` is 1 where `BLIT` is raw.
The optional transparent index is a source index (equal to the display index
for raw `BLIT`) and skips matching pixels. Images of up to 4,096 payload bytes
are read into RAM at `LOADIMAGE` (and the file is closed); larger ones stream
rows from storage. A raw `BLIT` of a cached image presents once; blits obey
`GUPDATE` and restore the caller's current ink. The display palette is shared
by all windows and tasks, so images with different palettes cannot be shown
correctly at the same time; a convention is to keep indices 0-7 for UI colours
and load image palettes at 8 and above. The session that last changed the
palette (`PALETTE`, `PALROT`, `PALSHIFT`, `PALFADE`, `IMAGEPALETTE`) owns it:
when its program ends or the task is killed, the palette from before the
first change is restored (a retained final image is then shown with the
restored palette). Image readers and handles belong to the interpreter
session and are released when it is destroyed. QIMG v1 is not supported.

RAM images and masks (QL/32-specific): `NEWIMAGE(w,h[,fill])` creates a
writable 4-bit image carrying a copy of the display palette; `GGRAB(x,y,w,h
[,image])` captures a window-#1 rectangle (clipped; unpresented `GUPDATE 0`
drawing included) into a new RAM image or into an existing one; `GPIXEL(x,y)`,
`IMAGEPIXEL(h,x,y)` read indices (-1 outside); `SETPIXEL h,x,y,v` writes RAM
images (0..15) and masks (0/1); `SAVEIMAGE h,path$ [FORCE]` writes QIMG v2 and
refuses to replace a file without `FORCE`. A mask is a separate 1-bit image
(`NEWMASK`, `MASKFROM(h,key)`, `LOADMASK(path$)`); `BLIT MASK m,h,x,y[,key]`
draws only pixels whose mask bit is 1 (and, with `key`, whose index differs
from it). `BLITRECT [MASK m,] h,sx,sy,sw,sh,dx,dy[,key]` draws a clipped
source sub-rectangle and a trailing `FLIP n` (1 horizontal, 2 vertical, 3 both)
mirrors any `BLIT`/`BLITRECT` (and its mask); `CLONEIMAGE(h)` copies an image or
mask into a new editable RAM image; `SAVESCREEN path$ [FORCE]` streams window #1
to a QIMG file without a handle. RAM images and masks belong to the session and count against its
image budget (CYD 24 KB total and 16 KB per image, Tenstar 512 KB / 256 KB,
host 8 MB / 1 MB); exceeding it is a trappable error. `CAPABILITY("image.ram")`
is 1. Not yet provided: 8-bit images, image-backed channels, scaled blits.

`GCOPY [#channel,] sx,sy,w,h,dx,dy[,op[,fill]]` copies the pixel rectangle
`(sx,sy,w,h)` to `(dx,dy)` within one window (QL/32-specific; SuperBASIC,
SMSQ/E and QPC have no rectangle-copy command). Coordinates are window-relative
pixels with the origin at the top left. Source and destination are clipped
independently to the window; zero `w` or `h` is a no-op and a negative size is
an error. `op` combines source and destination palette indices bitwise:
0 = copy (default), 1 = OR (`d | s`), 2 = XOR (`d ^ s`), 3 = invert-and
(`d & ~s`); other values are an error. The result is always as if every source
pixel were read before any destination pixel changed, so overlapping copies are
safe for all ops (op 0 is a `memmove`-style fast path; rows are walked in the
safe direction). A nonzero `fill` paints the vacated part of the source
(outside the destination) with PAPER. INK, OVER and the cursor are unaffected.
Only the changed rectangle is presented. Smooth list scroll up by one pixel row:
`GCOPY 0,1,w,h-1,0,0,0,1`.

Numbers print using locale-independent shortest round-trip decimal notation;
zero, including negative zero, prints as `0`. Strings print as their contents.
There is no implicit padding or number-to-string conversion outside PRINT.

`DATA` declares a source-ordered stream of values for later `READ` statements;
it does not execute as part of normal program flow. Each item is an expression,
and the expression is evaluated when `READ` consumes it, so variables and
functions use their values at that time. `READ` assigns consecutive items to
one or more scalar or indexed-array targets. All procedures and the main
program share one DATA cursor. Reading past the final item raises `End of
DATA`.

`RESTORE` resets the cursor to the first DATA item. `RESTORE lineNumber` moves
to the first DATA item on or after that numbered line; `RESTORE label` moves
to the first DATA item at or after the label. Line numbers are integer literals
from 0 through 32767, and labels follow the normal case-insensitive label
scope rules. If no matching DATA item follows the requested position, the
cursor is at end of DATA. Starting a program with `RUN` resets the cursor.
`EOF()` returns `1` when the DATA cursor is exhausted and `0` otherwise;
`EOF(channel)` retains its separate meaning as the non-consuming file-channel
EOF check.

```basic
DATA "red", "green", "blue"
READ first$, second$
RESTORE
READ first$

20 DATA 10, 20
30 RESTORE 20
40 READ x%, y%
```

The DATA cursor is QL/32-specific and does not claim SMSQ/E conformance yet.

`STOP` ends the current run at its own statement and returns an interactive
session to the command prompt. It retains the compiled run and its VM state.
The direct command `CONTINUE` resumes immediately after that `STOP`, preserving
variables, procedure locals, loop state, channels, and the DATA cursor. It is
not a program statement. `CONTINUE` with no saved run is an error.
Worker tasks started with `TASK` are separate sessions and are not cancelled by `STOP`,
but the stopped foreground run no longer drives them: on the CYD only a few frames were
observed to run afterwards. A director that wants its tasks to keep animating must stay
running (for example in a `PAUSE` loop) instead of using `STOP`. Editing,
loading, deleting, or clearing stored program lines invalidates the saved run;
direct commands that only change variables do not. `RUN` discards any saved
run and starts the stored program from its beginning. Reaching the end of a
program completes it normally and discards the continuation. This behavior is
QL/32-specific and does not change task suspension or cancellation commands.

The implemented block set includes:

```basic
IF condition THEN
    PRINT "yes"
ELSE
    PRINT "no"
END IF

FOR i% = 1 TO 5 STEP 1
    PRINT i%
END FOR

REPeat loop
    EXIT loop
END REPeat loop
```

QL/32 supports historical numeric-line jumps with `GOTO line_number` and
`GO TO line_number`. `GOTO` may also target a QL/32 named label declared as
`label:` at the start of a statement. Labels are case-insensitive and scoped
to the main program or the procedure/function where they are declared. Line
number targets must exist; `GOTO 0` restarts the main program. Named labels are
a QL/32 extension: the [cited SuperBASIC `GO TO` syntax](https://superbasic-manual.readthedocs.io/en/latest/G/go--to.html) targets a line number.
To protect loop and selection state, a jump cannot enter or leave a structured
`FOR`, `REPeat`, or `SELect` block, nor cross a procedure/function boundary.
Use structured loop control such as `EXIT` to leave those blocks.

```basic
10 PRINT "start"
20 GO TO 40
30 PRINT "skipped"
40 PRINT "line target"

GOTO finish
PRINT "skipped"
finish: PRINT "label target"
```

An `ELSE IF condition THEN` branch is written as an `ELSE` followed by a
nested `IF`; it is not a distinct `ELSEIF` keyword. Each nested `IF` has
its own `END IF`:

```basic
IF score% >= 90 THEN
    PRINT "A"
ELSE IF score% >= 80 THEN
    PRINT "B"
ELSE
    PRINT "Keep going"
END IF
END IF
```

The first `END IF` closes the nested condition and the second closes the
outer condition. The parser and pretty-printer shall preserve that nesting.
This matches the structure documented by the [SuperBASIC IF reference](https://superbasic-manual.readthedocs.io/en/latest/I/if.html).

Single-line `IF condition THEN statement [: statement ...] [ELSE statement
[: statement ...]]` is accepted when a statement follows `THEN` on the same
line; the body runs to the end of the line, needs no `END IF`, and an `ELSE`
binds to the nearest `IF`. A newline or colon after `THEN` starts the block
form. Without `INCLUDE`, the key constants `KKeySpace`, `KKeyEnter`,
`KKeyEscape`, `KKeyBackspace`, `KKeyTab`, `KKeyInsert`, `KKeyDelete`,
`KKeyHome`, `KKeyEnd`, `KKeyPageUp`, `KKeyPageDown`, `KKeyLeft`, `KKeyRight`,
`KKeyUp`, `KKeyDown` and `KKeyF1`..`KKeyF12` are built in with the values in
`ql32.inc`; a declared `CONST` of the same name takes precedence (QL/32-specific). These names are reserved: using one as a
variable, array, parameter, local, FOR/READ/INPUT target or definition name is a
compile error ("name is a reserved built-in key constant"), never a silent
shadow. `TICKS`, `TIMER`, `MIN`, `MAX`, `CLAMP` and `INSTR` are functions only
when followed by `(`; without it they remain ordinary variable names.

Definitions may read and write global arrays even when they appear before the
`DIM` that declares them (QL/32-specific; the array must be dimensioned before
the definition runs).

Block `IF`, `FOR`, `REPeat`, `EXIT`, and `SELect ON` use SuperBASIC
spellings. The M1 `FOR` target preserves the useful SuperBASIC range model:

```basic
FOR n% = 2, 4 TO 10 STEP 2, 12, 15 TO 9 STEP -2
    PRINT n%
END FOR n%

FOR n% = 1 TO 100: PRINT n%;: NEXT n%
```

The range list accepts comma-separated single values and intervals, mixed in
one list. An interval is `start TO end [STEP step]`; omitted step is 1.
Each interval proceeds inclusively in the direction of its step. A step that
points away from its end yields no values for that interval. A zero step is a
runtime error. QL/32 loop variables are numeric; Int32 variables follow QL/32
overflow rules, while floating variables use binary64. Historical ROM/SMSQ/E
differences in loop-variable types are not silently copied.

Both block and inline forms are in M1 scope. The block form ends with
`END FOR variable`. The inline form puts its body on the same source line and
does not require `END FOR`. The first implementation rejects nested inline
loops; block loops may still contain other block or inline loops.

`NEXT variable` advances to the next iteration, skipping the rest of the
current body; at the final value of an interval it does not advance beyond that
interval. It then proceeds through subsequent items in the range list before
ending the loop. When `NEXT` has no later value, it has no effect, allowing the
remaining body to run before `END FOR` closes the loop. Range expressions are
evaluated once, in source order, when the loop is entered.

`REPeat name` starts a block loop closed by `END REPeat name`; `REPeat name:`
starts an inline loop whose body continues to the end of that source line.
`NEXT name` restarts the named loop at its first body statement. A repeat loop
continues indefinitely unless an `EXIT name` leaves it. `EXIT name` also leaves
a named `FOR` loop, continuing after `END FOR` or after the inline loop body.
Loop-control statements must identify an open matching loop in M1, and may
target an outer loop from a nested loop. Omitted identifiers and nested inline
loops remain outside this explicit M1 syntax.

`SELect ON expression` is a numeric multi-way branch. Each arm starts with
`= value[, value ...]` or `= start TO end`; the optional final arm is
`= REMAINDER`. The first matching arm runs, then control continues after
`END SELect`. Ranges are inclusive. QL/32 currently compares singleton values
with exact binary64 equality, a QL/32-specific choice; historical
SuperBASIC's floating-point match behavior has not been established here.
`SELect ON` also accepts a string selector (QL/32-specific). Each arm then
holds strings: `= "UP"`, `= "A" TO "F"`, or a list mixing both. Matching is
byte-wise and case-sensitive with no implicit case folding (normalise with
`UPPER$`/`LOWER$`); ranges compare in byte (UTF-8 code point) order. A single
value containing `*` (any run) or `?` (any one byte) is a case-sensitive
pattern; to match a literal `*` or `?` write it as a range (`= "*" TO "*"`).
Arms are tried in order and the first match wins, so list exact values before
broader patterns. A selector/arm type mismatch raises a runtime error.
Only the block form is implemented; inline `SELect` is deferred. Optional
loop identifiers and historical ROM-specific quirks are deferred where they
do not fit this portable, explicit M1 contract.

Named loop ends and exits must match the opening loop. `IF` conditions use the logical truth rule finalized with the Boolean conversion table.

## 6. Procedures, functions, and scope

```basic
DEFine PROCedure ShowMessage(message$)
    LOCal prefix$
    prefix$ = "Message: "
    PRINT prefix$; message$
END DEFine

DEFine FuNction Square(value)
    RETurn value * value
END DEFine
```

Definitions are program-level. A function is called in an expression and must return a value; reaching `END DEFine` without one is a runtime error. A procedure is invoked as a statement. `LOCal` creates invocation-local names; `LOCal a(n), m%(r, c)` creates invocation-local arrays (ADR-009) whose bounds are evaluated on entry, which shadow same-named global arrays, may be passed to other procedures, and are released on return or error unwinding. Name lookup searches locals, parameters, then session globals. Recursion is supported with a bounded call stack; nested definitions are excluded from M1. Scalar arguments are copied into each invocation. A dimensioned array passed as a bare argument is aliased by the callee, so element updates are visible to the caller; forwarding that alias through another procedure/function is also supported. QL/32-specific array views (ADR-016): the argument `a(first TO last)` of a one-dimensional array passes an aliased window indexed `0..last-first`; views may be forwarded and narrowed, and out-of-range bounds are runtime errors.

Procedure declarations retain parenthesized parameter lists, but procedure
calls omit call parentheses: `ShowMessage "Hello"`. Function calls require
parentheses in expressions: `value = Square(4)`.

**QL/32-specific default parameters (ADR-005):** trailing scalar parameters may declare a literal default, `DEFine PROCedure box(x, y, col% = 7, label$ = "box")`; the caller may omit them. Defaults are a number (optional `-`) or, for `$` parameters, a string; non-default parameters may not follow a default. Wrong argument counts remain compile errors.

**QL/32-specific REF parameters (ADR-006):** `DEFine PROCedure swap(REF a, REF b)` marks scalar parameters as in/out. The argument must be a plain scalar variable of the same type suffix (global, local or another REF parameter); literals, expressions, arrays and `REF` with a default are compile errors. Semantics are value-result: the parameter starts with the variable's value and its final value is copied back when the procedure or function returns normally. Updates are not visible through the caller's variable during the call and are not copied back if the call ends in an error. Passing the same variable twice has an unspecified winner.

**QL/32 difference:** scalar arguments are passed by value by default; array parameters use reference semantics when the actual argument names a dimensioned array. Historical SuperBASIC procedure parameters can be passed by reference. These calls are class Q unless a compatible form is added later.

## 7. Arrays

`DIM array%(upper)` and multidimensional variants are implemented. QL/32 indexing starts at zero: `DIM a%(3)` creates indexes 0 through 3 inclusive. One `DIM` may declare several arrays: `DIM a(2), b$(1,1)` (QL/32-specific). [SuperBASIC's numeric `DIM`](https://superbasic-manual.readthedocs.io/en/latest/D/dim.html) uses the same zero-based inclusive bounds; the indexing rule may earn class S after conformance tests. QL/32's dynamic UTF-8 string arrays do not reproduce the historical fixed-length string-array model and are class Q. Elements start with the type default. Every dimension is bounds-checked; allocation failure is a runtime error. On ESP32 boards `DIM` also fails with a runtime error when the array would exceed the largest free heap block (QL/32-specific; host-tested, not yet verified on the CYD). The host allocation limit is one million elements per array; board-specific limits remain to be measured. Dimensioned arrays can be passed to procedure/function parameters by reference.

String values, including scalar string variables and quoted string literals,
support SuperBASIC-style, one-based inclusive slices: `text$(4 TO 8)`,
`text$(TO 10)`, `text$(10 TO)`, and `"ahoj"(1 TO 2)`. A single index
selects one character, and an empty `text$()` selects the whole string. QL/32
uses start 1 and the string length as the defaults for omitted bounds; an end
past the length is clipped to the string length. Indices count UTF-8 code
points. A start outside the string or a reversed range is a runtime error.
**Slice assignment (ADR-007, QL/32-specific):** `text$(2 TO 4) = "abc"`, `text$(TO 3) = x$`, `text$(5 TO) = x$` and `text$() = x$` replace the selected code points of a scalar string variable with the right-hand string. The replacement may have a different length, so the string shrinks or grows. The range follows the read rules (start and end in range, end clipped to the length, reversed range or start outside the string is a runtime error; an empty string may be assigned whole with `s$() = ...`), the right side must be a string, and the target must not be a constant. A single-index `s$(n) = ...` is an array-element assignment and is unchanged; use `s$(n TO n) = ...` to replace one character. The target may be a local, a global or a `REF` parameter. The replacement happens in place on the existing string, with no intermediate copies of the whole string.

This is a QL/32-defined subset: descriptors on string
arrays are not yet supported, and SuperBASIC ROM variants differ in omitted
bound behavior. `LEN(string$)` returns the number of UTF-8 code points in a
string or string slice. `LEFT$(string$, count)` and `RIGHT$(string$, count)`
return up to the requested number of code points from the beginning or end.
`MID$(string$, start[, count])` uses a one-based start; if count is omitted,
it returns the rest of the string. Counts may be zero and are clipped at the
available characters. A negative or fractional count, or a non-positive or
fractional `MID$` start, raises an invalid-argument error. A positive start
beyond the string returns an empty string. These functions count UTF-8 code
points, as `LEN` and QL/32 string slices do. Unlike the original QL ROM's
coercion behavior, QL/32 requires string arguments. SuperBASIC expresses
equivalent operations with slices; OPL tests support zero-length results,
clipping at the string end, and invalid negative arguments; Annex32 documents
an optional `MID$` length. QL/32 combines those useful behaviors without
claiming source compatibility with either dialect. See the
[SuperBASIC string-slicing reference](https://superbasic-manual.readthedocs.io/en/latest/D/dim.html),
[`LEN` reference](https://superbasic-manual.readthedocs.io/en/latest/L/len.html),
and OPL/Annex references in [docs/reference](../reference/README.md).
`REPT$(string$, count)` returns `count` complete copies of the string, so
`REPT$("ab", 3)` returns `"ababab"`. A zero count or empty input returns an
empty string; negative or fractional counts are invalid. This OPL-inspired
function is QL/32-specific and differs from SuperBASIC `FILL$`, whose second
argument is the requested output length.
`CODE(string$)` returns the Unicode code point of the first character, or 0
for an empty string; `ASC` is an OPL-compatible alias. `CHR$(code)` returns
the UTF-8 string for a Unicode scalar value (0 through 0x10FFFF, excluding
surrogates). `LOC(haystack$, needle$)` returns the one-based code-point
position of the first match, or 0 if absent; an empty needle returns 1. Search
folds ASCII letter case and compares non-ASCII UTF-8 bytes exactly. These
functions are QL/32-specific adaptations of the SuperBASIC and OPL interfaces;
their character-code semantics do not claim compatibility with historical
8-bit character sets.
`INSTR(haystack$, needle$[, start])` returns the one-based code-point
position of the first case-sensitive match at or after code point `start`
(default 1), or 0 if absent. `start` must be an integer >= 1 (otherwise a
runtime error); a `start` beyond one past the end returns 0, and an empty
needle returns `start` when `start` is within one past the end. `LOC` is the
case-insensitive form. `MIN(a, b)` and `MAX(a, b)` return the smaller/larger
number; `CLAMP(v, lo, hi)` limits `v` to `lo..hi` (`lo > hi` is a runtime
error). `TICKS()` (alias `TIMER()`) returns monotonic milliseconds since boot
from a 64-bit counter, so it never wraps at 2^32 ms (~49 days); a BASIC number
is a binary64 double, exact for integers up to 2^53 ms (~285,000 years).
Large round values print in shortest form (for example `5e+09`).
`UPPER$(string$)` and `LOWER$(string$)` change ASCII letters and leave all
other UTF-8 bytes unchanged. `STR$(number)` returns the same compact numeric
format used by `PRINT`; it accepts finite numeric values only. These are
QL/32-specific string utilities, not OPL's width- and precision-based
`GEN$`, `FIX$`, `NUM$`, or `SCI$` formatters.

### 32-bit integer bit functions and literals

QL/32 keeps `AND`, `OR`, `XOR`, and `NOT` as logical operators that return
numeric `1` or `0`. Bit manipulation uses the explicit functions `BAND(a,b)`,
`BOR(a,b)`, `BXOR(a,b)`, `BNOT(a)`, `ROL(value,count)`, and
`ROR(value,count)`. `SRA`, `SRL`, `SLA`, and `SLL` provide right and left
shifts. They operate on unsigned 32-bit values represented as
exact binary64 integers, from 0 through 4294967295. A value outside that range,
a fraction, or a non-finite value raises an invalid-argument error. `BNOT`
inverts exactly 32 bits. Rotation counts may be any finite integer; they wrap
modulo 32, including negative counts. Results are unsigned values in the same
range. Shift counts must be nonnegative integers. `SRA` fills vacated high
bits with the original most significant bit; `SRL` fills them with zero.
`SLA` fills vacated low bits with zero; `SLL` fills them with one. For counts
of 32 or more, `SRA` returns all sign bits, `SRL` and `SLA` return zero, and
`SLL` returns `&HFFFFFFFF`. These shift definitions are QL/32-specific.

Hexadecimal integer literals use `&H` or `&h`; binary literals use `&B` or
`&b`. Both accept at most 32 bits and must contain at least one valid digit.
Overflow and invalid digits are syntax errors. `HEX$(value)` and `BIN$(value)`
return uppercase hexadecimal digits or binary digits, with no prefix and no
leading zeroes (zero is returned as `"0"`). These functions and literals
provide conversion to and from numeric values without changing the meaning of
logical operators. QL/32's 32-bit unsigned profile is QL/32-specific; Annex32
provides bitwise operators and shifts, while SuperBASIC references describe
bitwise operations separately from Boolean operations. OPL32 code commonly
combines integer flags with `OR`; these similarities are design references,
not a compatibility claim. See [Annex32's bitwise reference](https://cicciocb.com/annex32help/V1.43/start.htm),
the [SuperBASIC operator appendix](https://superbasic-manual.readthedocs.io/en/latest/Appendices/Appendix11.html),
and the OPL samples noted in [docs/reference](../reference/README.md).

`FREE()` returns a comma-delimited string containing the current free-memory
estimate in bytes, the largest contiguous free block in bytes, and the number
of free blocks, and the number of allocated blocks reported by the allocator,
in that order. A platform without
fragmentation metrics leaves the unavailable fields empty while preserving the
comma positions. `FREE(0)` returns the free-memory estimate as a number;
`FREE(1)` returns the largest contiguous free block as a number, and `FREE(2)`
returns the number of free blocks as a number; `FREE(3)` returns the number of
allocated blocks. ESP32 reports all four values
for byte-addressable heap. Linux supports only selector 0; selectors 1 to 3
report that allocator fragmentation metrics are unavailable. Selectors must
be integer values from 0 through 3. `ql32.inc` defines
`KFreeTotal`, `KFreeContiguous`, `KFreeFragments`, and `KFreeAllocated` for the selector values.
Values are platform memory snapshots, not exact counts of memory owned by the
current BASIC session. QL/32-specific: when a platform sets admission limits,
starting a task, the first drawing or `WINDOW` of a task whose canvas does not fit,
`MUSIC PLAY`/`BEEP`, or a `MODE` change to a larger display fails
with an out-of-memory error such as `not enough memory for a new task: need
14336 bytes free (6144 contiguous), have 9000 free, 4000 largest`, leaving
running tasks unaffected and the session usable. The target shell's separate `MEM` command is not
implemented.

## 8. Immediate mode, commands, and errors

Immediate statements execute without changing stored program source. Entering a
line numbered 1 through 32767 stores it without executing it; entering another
line with the same number replaces the whole stored line. The last occurrence
of a repeated number in one input batch wins. A numbered line containing only
whitespace deletes that stored line. A comment-only line is stored as a no-op,
so it can retain a program comment. In stdin command batches and the persistent
terminal REPL, numbered lines are stored in memory and `LIST`, `RUN`, and
`NEW` are supported. The REPL processes one entry at a time, preserves session
state, and continues after an entry error. `LIST` prints
ascending line numbers with recognized keywords canonicalized; `RUN` clears
variables and executes the stored lines; `NEW` clears the program and
variables. Each numbered replacement is checked against a candidate program
before the old line is replaced. Incomplete block prefixes are accepted so
multi-line structures can be entered incrementally; unresolved procedure and
function calls are bound when `RUN` compiles the complete program. Unnumbered
statements execute immediately. A `.bas` file passed to the Linux CLI is a
complete source unit executed in file order; it does not edit a persistent
interactive program. The REPL command processor provides `LOAD`, `SAVE`, `DIR`,
`DELETE`, `RENAME`, `FORMAT`, and `CD`. `LIST line` selects one exact line;
`LIST start TO end` selects an inclusive range, `LIST start TO` continues to
the final stored line, and `LIST TO end` begins at the first stored line.
The legacy `LIST start-end` range syntax remains accepted. The channel may
also be written first as `LIST #ch, selector`. QL/32-specific extensions:
`LIST PROC` / `LIST PROCEDURES` and `LIST FN` / `LIST FUNCTIONS` print one
signature line (name and parameters, no program lines) per definition in
program order, and print nothing, without error, when none are defined;
`LIST PROC name` / `LIST FN name` (case-insensitive, optional `#ch,`) print the
stored lines from `DEFine` to `END DEFine`, and an unknown name, or a name of
the other kind, is an error. Definitions are found by scanning stored lines
whose first statement is the `DEFine` header. `LIST GLOBALS` and
`LIST LOCALS` print `name = value` lines sorted by name, then array bounds. With
a DEBUG task attached they read its debug snapshot (LOCALS = innermost call
frame); otherwise GLOBALS shows the interactive session variables and LOCALS is
empty. Empty output is not an error. The `GLOBALS` and `LOCALS` debug commands
are aliases with the same sorted output (no DEBUG task required). `RUN` does not
expose the finished program's variables to the session. `RENUMBER` defaults
to start 10 and step 10; `RENUMBER start, step` supplies both values. It
rewrites numeric `GOTO`, `GO TO`, and `RESTORE` targets when they refer to a
stored line, and commits only if the renumbered program validates. It rejects
line-number overflow without changing the program. `DELETE lineNumber1,...` atomically
removes the listed numbered program lines and validates the result once, so a
matching block start and end can be removed in one command. `DELETE path$`
continues to remove a file; a quoted string or string variable is treated as a
path. `LOAD "path.bas"` accepts either
numbered BASIC source or unnumbered source. Unnumbered non-empty lines receive
line numbers 10, 20, and so on in
file order; blank lines are skipped. A file cannot mix numbered and unnumbered
source lines. After loading, use `LIST` to inspect the numbered program and
`RUN` to execute it.

`HELP` lists the implemented REPL commands, BASIC statements and commands, and
built-in functions. It includes commands that require optional runtime services;
those commands may report that a required service is unavailable when used.
`PAGER ON` enables per-session pagination for generated listings such as `HELP`,
`LIST`, `DIR`, and `TASKS`; it is off by default. Page size follows the output
window's text rows and columns. Submit an empty line for the next page, `L` to
advance one line, or `Q` to stop the listing. While waiting, only the requesting
session is suspended. Graphics UI adapters display the prompt as an on-screen
input panel; keyboard and serial text can answer it. `PAGER OFF` disables
pagination and `PAGER` reports the current mode.

`LIST FORMAT [n]` is a QL/32-specific per-session shell setting (not SMSQ/E
behaviour) that pretty-prints listings shown on screen. `0` is raw and the
default; `1` indents blocks by two spaces per level; `2` colours tokens; `3`
does both; `ql32.inc` names these values `KListRaw`, `KListIndent`, `KListColour` and
`KListBoth`. Without a value it prints the current setting; values above 3 are
rejected. Indented blocks are `FOR`/`END FOR`, `REPeat`/`END REPeat`,
`SELect`/`END SELect`, multi-line `IF`/`END IF` (`ELSE` aligns with its `IF`) and
`DEFine PROCedure|FuNction`/`END DEFine`; inline `FOR`/`REPeat` and single-line
`IF` do not indent, and strings and `REMark` text are never inspected for
keywords. Depth is computed from the first program line, so `LIST a TO b` and
`LIST PROC|FN name` indent as in the whole listing. Colour classes are keywords,
strings, comments, numbers and PROC/FN names, drawn by switching INK for each
token and restoring the window's ink afterwards, with inks chosen to contrast
with the current paper. The transform is display-only: stored source, `SAVE`,
`EDIT`, `LIST` to files or non-window channels (`LIST #file`, `LIST #null`) and
`LIST GLOBALS|LOCALS` stay raw, and colour is not applied on a console stream
without a graphics window. `DEFAULTS` (without `SAVE`/`LOAD`) resets the setting
to 0; it is not stored in `ql32.cfg`.

Storage paths may select a named drive with a prefix before the colon:
`FFS:` is the internal flash filesystem and `SDC:` is the removable SD card.
For example, `DIR "FFS:/"`, `LOAD "SDC:/mandelbrot.bas"`, and
`SAVE "FFS:/test.bas"`. Drive names are case-insensitive. The slash after the
colon marks the drive root; paths remain inside that drive, and `..` cannot
escape its root. A drive prefix can be used by any operation that accepts a
storage path, including `LOAD`, `SAVE`, `DIR`, `INCLUDE`, `TASK`, and file
channels, as well as the file commands below.

`DIR [#channel] [path|pattern]` lists the immediate entries of a directory
in the storage adapter's name order; directory names end in `/`. The last path
component may contain `*` (any run) and `?` (any one character), matched
case-insensitively. With no path it lists the session's current directory.
`CAT [#channel] [path|pattern]` (QL32-specific) prints a detailed listing:
directories first, then files, each group in case-insensitive name order, with
raw byte sizes right-aligned (`<DIR>` for directories), a
`N file(s), M dir(s), S bytes` line, and `Total:`, `Used:`, `Free:` byte counts
for the drive holding the listed path. The space lines are omitted when the
storage adapter cannot report capacity (`StorageService::space()` returns
`known=false`). `DIR DETAILS` was replaced by `CAT` and now reports an error.
Both commands honor the output channel and the pager. `CD path$` changes that
directory for the current interpreter session. `CD` accepts a quoted path, a
string variable, or a bare path such as
`CD ..`; relative paths start at the current directory. `.` and `..` components
walk the directory tree, and a drive-qualified path selects its root or a
directory on that drive.

`DELETE lineNumber1,...` deletes the listed program lines atomically. The
candidate program is validated once after all removals, and a failed edit
leaves the stored program unchanged. `DELETE path$` removes a file and
`RENAME path$,newpath$` (or `RENAME path$ TO newpath$`) moves a file.
QL/32-specific file commands (no SMSQ/E compatibility is claimed): `COPY source TO
destination [FORCE]`, `MOVE source TO destination [FORCE]`, `DELETE path [FORCE]` and
`MKDIR directory` and `RMDIR directory [FORCE]`. Sources may use `*`/`?` wildcards in the leaf name only; a
source or destination may be `#channel` for `COPY` (file channels as sources; bytes are
copied unchanged). A destination ending in `/` or naming an existing directory receives
files under their own names; several sources require a directory destination. `COPY`
and `MOVE` refuse to overwrite and `RMDIR` refuses non-empty directories unless `FORCE`
is given; a `DELETE` wildcard matching more than one file asks `Y/N` unless `FORCE`, and
programs or sessions without a UI fail instead of prompting. Zero wildcard matches is an
error. Drive roots and the current directory are never removed. Copies stream in
2048-byte slices through a temporary file, so the scheduler is never blocked; `MOVE`
across drives is copy, size verification, then source removal. The first failure stops
the command and reports how many items completed. Every slice is bounded by time (also
while removing a large directory tree), and a job running longer than about 1.5 s prints a
throttled progress line (`Deleting 37/120...`, `Removing dir: 37 file(s) deleted...`) on
the output channel; ESC cancels it. The CYD debug bar shows ` IO done/total` while a file
job runs. Wildcard expansion streams the directory through the bounded cursor, and wildcard `DELETE` and recursive `RMDIR` work in batches of 64 names, so no allocation grows with the number of files. Path queries (QL/32-specific): `FILETYPE(path$)` returns -1 missing, 0 file, 1 directory (named `KFileMissing`, `KFileRegular`, `KFileDir` in `ql32.inc`) and `FSIZE(path$)` the byte size (-1 missing, 0 for a directory) without opening a channel; both use the normal path rules (drive prefixes, current directory) and raise trappable service errors for an unavailable device. `FILENAME$`, `FILEDIR$`, `FILEEXT$` and `FILEBASE$` split a path string purely textually at the last `/` or `:`; the extension is the text after the last dot of the file name, empty for no dot, a leading dot or a trailing dot. Directories cannot be copied. **In programs**: `COPY`, `MOVE`, `DELETE`, `RMDIR`, `MKDIR`, `DIR` and `CAT` are also statements, with string-expression paths (`COPY a$ TO b$ [FORCE]`, `DELETE p$ [FORCE]`, `DIR [path$]`). Programs never prompt: whatever the shell would ask about (overwrite, wildcard `DELETE`, non-empty `RMDIR`) fails with a trappable permission error unless `FORCE` is given. Jobs run in the same bounded slices and yield to the scheduler; `#channel` endpoints and `DIR #ch` are shell-only, and `DIR`/`CAT` print to the session console. A user `DEFine PROCedure` with one of these names takes precedence. `MKDIR` fails if the path exists or its parent is
missing. On `FFS:` (SPIFFS, which has no directory entries) `MKDIR` succeeds without
creating anything: a directory exists once a file with that prefix exists, so a repeated
`MKDIR` there is not an error and an empty directory cannot be listed or removed.
Previously. Their paths are resolved relative to the
current directory unless drive-qualified. Rename fails if the destination
already exists; file deletion applies to files, not directories. `FORMAT path$`
recursively deletes all files and subdirectories
inside the selected directory while leaving that directory in place. To erase
a volume, pass its root, for example `FORMAT "SDC:/"`. Formatting is
destructive. File commands accept quoted paths or string variables; `CD`,
`DIR`, and `FORMAT` also accept bare path text. Relative include paths stay on
the drive of the including file.

Unprefixed paths continue to use the platform's default storage drive.
Attempting to use a drive that is not mounted reports a storage-unavailable
error. These names describe logical storage roles; a platform may implement
`FFS:` with SPIFFS, LittleFS, or another flash filesystem.

The scheduler-backed embedded REPL also provides `TASKS`,
`TASKRESULT id`, `TASKCHANNELS id`, `LOGON id`, `LOGOFF`, `KILL id`,
`TASKVIEW id,origin-x,origin-y,width,height[,offset-x,offset-y]`, `SLICE [instructions]`,
`PRIORITY task-id,weight`, `SUSPEND id`, and
`RESUME id`. `TASK` reads source through the configured storage service and
starts a task. Its statement form `TASK "path.bas"` reports the new task ID to
console channel `#0`; `task_id = TASK("path.bas")` returns the ID without
printing. Add `KTaskWait` to wait for completion:
`TASK "path.bas", KTaskWait` or `task_id = TASK("path.bas", KTaskWait)`.
`TASK path, arg$` or `TASK path, flags, arg$` passes a string that the worker reads with
`ARG$()` (empty when none was given; `arg$` stays an ordinary variable name).
A supervisor (or already privileged) caller may add `KTaskSupervisor` (2) to grant the
child the supervisor-only commands: `TASKVIEW`, `TILE`, and the statements
`PRIORITY id, weight`, `SUSPEND id`, `RESUME id`, `SLICE n`, `WINDOWMODE ISOLATED|SHARED`
and `DEBUGBAR ON|OFF` (the format form `DEBUGBAR "..."` is a supervisor shell command only). Other callers get an error. These statement names are not reserved:
a variable or user definition with the same name wins.
Wait mode focuses the child while it runs, then resumes the caller. Child
failure details are available through `ERR`, `ERR$`, and `ERRX$`. Without wait
mode, source completion leaves the task at its own interactive prompt with its
variables, program, graphics window, and channels retained. `TASKS` lists task
IDs, source name, priority, state, and errors, along with the global instruction
slice; suspended tasks also show their saved resume priority. The source name
(QL/32-specific) is `SUPERVISOR` for the supervisor, otherwise the file passed
to `TASK` with its directory and extension removed. Names longer than 10
characters show the first 7 and last 3 characters joined by `..` (for example
`ffs:/name_long_very_12.bas` is listed as `name_lo.._12`), so a numeric suffix
stays visible; the column is therefore up to 12 characters wide. Tasks started
without a file show `(inline)`. `TASKRESULT` reports it as `File:`.
`PAUSE delay` suspends only the calling task for `delay` milliseconds while
the scheduler continues running other tasks. The delay must be numeric and in
`0..4294967295`; fractional values round up to the next millisecond. `PAUSE 0`
yields until the next scheduler turn. A timed wait appears as `WAITING_TIME`.
The millisecond unit follows Annex32's `PAUSE` reference; task-local scheduling
and the accepted range are QL/32-specific ([Annex32 PAUSE](https://www.cicciocb.com/annex32help/V1.518/start.htm)).
`BEEP duration, pitch [, waveform]` plays a tone and suspends only the calling
task for `duration` milliseconds (`WAITING_TIME`, like `PAUSE`). `duration` is an
integer `1..600000`, `pitch` an integer Hz value `20..10000`. `waveform` is
optional (default `"SQUARE"`): a case-insensitive string `"SQUARE"`, `"SINE"`,
`"TRIANGLE"`, `"SAW"`/`"SAWTOOTH"`/`"/|"` (rising) or `"SAWDOWN"`/`"|\\"`
(falling), or a number `0..4` in that order. Negative, fractional, or
out-of-range values raise a runtime error. `VOLUME level` sets the global output
level for `BEEP` and `MUSIC` (integer `0..255`, default `128`; not per session,
and not persistent across reboot). Playback readback (QL/32-specific)
uses function syntax in expressions: `MUSIC STATE()` (0 stopped or finished,
1 playing, 2 paused), `MUSIC POS()` and `MUSIC LEN()` (milliseconds; `LEN` is
0 when the length is unknown, as for PT3, SQT, and MOD; `POS` is the elapsed playing
time for every format, and for PT3/SQT it keeps counting through loops), `MUSIC VOLUME()`
(0..255) and `MUSIC TITLE$()` (song title from VTX, YM, or MOD metadata, else empty).
`MUSIC VOICES()` returns the number of tracked voices of the current song (3 for AY
formats, 4 for MOD, 0 when stopped or no song) and `MUSIC LEVEL(n)` the peak level
`0..15` of voice `n` (`1..VOICES()`) in the last rendered audio block, before the
global `VOLUME`; it is 0 for an out-of-range `n`, while paused, and while only a
`BEEP`/`MUSIC TEST` tone plays. `n` must be an integer. Both are QL/32-specific and need
a music service (otherwise a service-unavailable error, like the other readbacks).
A program detects the end of a song by `MUSIC STATE() = 0`; a song with a
loop point repeats indefinitely, so its `STATE()` stays 1 and `POS()` falls
back at each repeat. Without a music
service (Linux host) they raise the trappable "music service unavailable"
error. A tone from the session that owns the audio
output mixes with its `MUSIC`; another session gets `ResourceBusy`. Without an
audio service (Linux host, boards lacking the `Audio` capability) both commands
raise "audio service unavailable". These commands are QL/32-specific: the
SMSQ/E `BEEP duration, pitch [, pitch2, grad_x, grad_y, wrap, fuzzy, random]`
form uses QL sound-chip units and a different signature, and QL/32 does not
claim compatibility with it.
`TASKRESULT id` prints all available properties. In expressions,
`TASKRESULT(id, selector)` returns one property selected by `KTaskResultStatus`,
`KTaskResultChannels`, `KTaskResultErrorCode`, `KTaskResultErrorDetail`,
`KTaskResultKind`, `KTaskResultPriority`, `KTaskResultResumePriority`,
`KTaskResultCanvasOriginX`, `KTaskResultCanvasOriginY`,
`KTaskResultCanvasWidth`, or `KTaskResultCanvasHeight`; include `ql32.inc` to
use these named constants. The canvas origin is signed screen-space; width and
height must be positive integers.
`GETTASK(KTaskCount)` returns the number of retained task records, including
the supervisor and completed records. `GETTASK(KTaskHandle, position)` returns
the task ID at a zero-based position in ascending task-ID order. These
supervisor-only selectors allow a program to enumerate tasks and inspect their
state with `TASKRESULT`.
`TASKVIEW id,origin-x,origin-y,width,height[,offset-x,offset-y]` changes the
selected task's screen-space canvas origin and clipping dimensions. It is
supervisor-only. `origin-x` and `origin-y` may be signed integers; `width` and
`height` must be positive integers. Each task's `WINDOW x,y,width,height`
positions remain relative to that task's local origin `(0,0)`. The compositor
adds the optional signed offsets to those local positions, then clips the
rendered content to the fixed viewport rectangle and display. Positive offsets
move content right and down; negative offsets move it left and up. Omitting the
offset pair resets both offsets to zero. For example, `TASKVIEW id,80,60,160,120`
shows a 160×120 crop at screen position `(80,60)`, while
`TASKVIEW id,80,60,160,120,-40,-20` shifts the task canvas 40 pixels left and
20 pixels up inside that same crop.
**Layering.** Each task owns a separate window that the display composites above the
supervisor's console canvas; drawing the supervisor issues under a task window (after
`TASK` or `TASKVIEW`) is hidden or cut at the window edge. A caption over a tile must
therefore be drawn by a task (a small caption task with its own `TASKVIEW` slot) or by
the supervisor before the tile is shown. QL/32 has no supervisor overlay layer yet.
`TASKCHANNELS id` lists a session's reserved and opened handles with endpoint
types. `LOGON id` routes embedded console input to an idle worker so immediate
BASIC commands operate in that session; `LOGOFF` returns to the supervisor.
The prompt includes the attached task ID. `KILL id` stops an active task, or
removes a completed, failed, or cancelled task record and its saved result.
Log off before killing the currently attached session. `SLICE` reports or
changes the number of bytecode instructions allowed per scheduler turn (default
128, valid range 1..65536). `PRIORITY id,weight` sets a task's scheduling
weight to a non-negative 32-bit integer; the default is 4. Higher weights
receive proportionally more turns under smooth weighted round-robin scheduling.
`SUSPEND id` saves the task's current priority, sets priority to 0, and retains
its interpreter state and channels. `RESUME id` restores the saved priority.
`PRIORITY id,weight` sets the current and baseline priority directly; assigning
0 clears a saved resume priority and disables the task until a positive
priority is assigned. Resumption is manual, with no automatic wake-up timer.
`TASKS` marks tasks with a saved weight as suspended, and zero-baseline tasks as
disabled. It writes to the current print channel,
initially `#1`; `TASKS #channel` redirects one listing. Log off before
suspending the currently attached task.
These QL/32-specific commands are not available in the Linux command loop.
`ERR` returns the current QL/32 error code, `ERR$(code)` returns its message,
and `ERRX$` returns contextual detail for the current task error. Error code 0
means no error; positive codes are stable QL/32 codes, with no SMSQ/E numeric
compatibility claim.

`MUSIC PLAY "path"` selects the decoder from file content: VTX, compiled Sound Tracker
(STC, below), or Atari ST / Amstrad
YM (QL/32-specific player; LHA-wrapped `-lh5-`/`-lh0-` level-0 or raw). YM2!, YM3!,
YM3b, YM5! and YM6! are supported, including YM5/YM6 effects: SID voice, digi-drum
(8-bit unsigned/signed or 4-bit), sync-buzzer, and sinus-SID (approximation: 16-step
sine amplitude shape, QL/32-specific). Effect decoding follows the behavior of
arnaud-carre/StSound (MIT, behavioral reference only, independent code): YM5 slot 0 is
always a SID voice and slot 1 a digi-drum (no type bits); YM6 uses the type bits; a SID
gate or sync-buzzer is clocked by the MFP timer (2457600 Hz / (prescaler x count)), a SID
square lasts two timer ticks, and the sync-buzzer restarts the envelope on each tick with
the shape taken from the voice volume nibble. YM2 follows the Mad Max conventions:
any register 13 write means shape 10 with register 12 forced to 0, and register 10 bit 7
selects a digi-drum on voice C at (MFP/4)/register 12. The Mad Max drum samples are NOT
built in (licensing unclear), so those drums are muted unless a bank is supplied with
`YmSong::setDrumBank`.

YMT1 (YM-Tracker 1, e.g. `KNUCKLE.YM`; LHA-packed or raw) is a sample tracker, not a
register dump: 1-4 voices of 4-byte lines (note, volume, frequency) that retrigger
8-bit digi-drums, played by a QL/32 sample mixer without the AY core. Line semantics
follow the behavior of arnaud-carre/StSound (behavioral reference only, independent
code): frequency 0 stops a voice, note 0xff keeps the running sample, volume bit 6 loops
the sample, output is scaled by 1/(32 x voices). On boards the lines are transcoded into
the plane cache like other YM files, so only the 8 KiB LH5 window and small plane
windows are held in RAM. Not supported: YMT2 and MIX.
The whole song is decoded into RAM (up to 1.5 MiB unpacked, so large songs need PSRAM).

PT3 (QL/32-specific player of ProTracker 3 / Vortex Tracker II modules, version
0-9, any of the four tone tables). One AY chip at 1.7734 MHz, 50 Hz player tick,
modules up to 64 KiB held in RAM. The song loops to its loop position until
stopped. Not supported: TurboSound (second module / `02TS` footer; the extra data
is ignored). Note and volume tables are factual numeric data; the player logic is
an independent implementation. The file type is detected from content.

SQT (QL/32-specific player of SQ-Tracker modules, up to 64 KiB, one AY chip at
1.7734 MHz, 50 Hz tick, loops to the module loop position). SQT has no signature:
it is recognised by the fixed pointer-table geometry (98-byte samples, 34-byte
ornaments), checked after VTX, YM and PT3. Player logic is an independent
implementation; the note table is shared numeric data.

VTX: files up to 256 KiB and register streams up to 512 KiB are accepted (about
10 minutes at 50 Hz); a stream length that is not a multiple of 14 is truncated to
whole frames. Stereo mode bits are parsed but the DAC output is mono, so all
three voices are mixed equally.

`MUSIC WAV "path"` (QL/32-specific, not SMSQ/E) streams an uncompressed PCM WAV
file from storage without loading it into RAM (2 KiB read buffer). Supported:
8-bit unsigned or 16-bit signed, mono or stereo (averaged to mono), 4000-48000 Hz
(linearly resampled to the 22050 Hz output). Other formats raise a runtime error.
WAV plays in the music slot of the platform-neutral mixer, so BEEP and MUSIC TEST
mix over it; the audio output remains owned by one session at a time.

| Code | `ERR$` message |
| ---: | --- |
| 0 | No error |
| 1 | General failure |
| 2 | Invalid argument |
| 3 | Syntax error |
| 4 | Type mismatch |
| 5 | Value out of range |
| 6 | Numeric overflow |
| 7 | Division by zero |
| 8 | Out of memory |
| 9 | Invalid path |
| 10 | Not found |
| 11 | Permission denied |
| 12 | Input/output error |
| 13 | Service unavailable |
| 14 | Invalid handle |
| 15 | Invalid task ID |
| 16 | Invalid task state |
| 17 | Task cancelled |
| 18 | Task resource limit reached |
| 19 | Operation not supported |
| 20 | Invalid task result selector |
| 21 | Task has not completed |
M2 also provides QL/32-specific `OPEN`, `READ$`, `EOF`, `WRITE`, and `CLOSE`
channel operations. File endpoints support reads and writes; serial endpoints
write to serial output, and null endpoints discard output. Value-returning
operations use function syntax while `WRITE channel, text$` and `CLOSE channel`
are statement commands. See
[QL32-API-001](QL32-API-001.md). `EDIT [lineNumber]` loads a stored numbered
line into the REPL editor. With no number, it opens the last line selected with
`EDIT`, or the first program line when no line has been edited yet. On serial
REPLs, Left/Right move the cursor, Ctrl+Left/Right move by words, Home/End move
to the line boundaries, and Backspace/Delete remove characters. While a stored
line is being edited, Up/Down loads the previous/next existing numbered line.
At an ordinary empty prompt, Up recalls the last submitted BASIC line. Enter replaces the line; clearing the
buffer then pressing Enter submits the line number alone, deleting that line.
The host stream REPL displays the selected line and accepts a replacement
numbered line; an empty response deletes it. Invalid numbers and line numbers
that are not in the stored program are rejected without changing the program.
`STOP` in a stored BASIC program returns to the prompt with its run state
retained; direct `CONTINUE` resumes after the `STOP`. The debugger's resume
command is written `DEBUG CONTINUE` to keep it distinct from BASIC continuation.

Channels are universal session-owned I/O handles. `#0` is reserved for the
command/error console and keyboard input; `#1` is reserved for user/program
output and graphics. Window, file, serial, null, and future network endpoints
share one handle namespace. Generic `OPEN(deviceKind, parameters...)` returns
an automatically allocated channel handle; the device kind is a typed token,
not a string. Programs do not select channel numbers when opening endpoints.
Commands that perform I/O or drawing may select a channel explicitly, for
example `PRINT #out, text$`, `LIST #out`, `PLOT #window, x, y`, or
`CIRCLE #window, x, y, radius, 1`. `RECT` and `CIRCLE` accept an optional
`fill` flag: omit it or use `0` for an outline, or use `1` for a solid shape.
`PLOT` draws one pixel in the selected window's current ink color. Unqualified
`OVER mode` selects how covered pixels are written by graphics commands:
`0` sets pixels to `INK`, `1` clears them to `PAPER`, and `2` XORs the existing
palette index with `INK`. `OVER` applies to `PLOT`, `LINE`, `RECT`, `CIRCLE`,
and graphics `TEXT`; it does not affect `PRINT`. Its state belongs to the
selected graphics channel and defaults to `0`.
`AT row,column` positions subsequent normal text output on the current output
channel; `AT #channel,row,column` selects a screen channel explicitly. Text
rows and columns are positive integers and one-based, with `(1,1)` at the
top-left cell. For example, `AT 1,1` selects the first cell. This is separate
from graphics commands, whose pixel coordinates start at `(0,0)`.
Geometric numeric arguments to `WINDOW`, `PLOT`, `LINE`, `RECT`, `CIRCLE`, and
`TEXT` are floored to whole pixels. Values must be finite and fit the
32-bit pixel-coordinate range; window and shape dimensions must remain positive
after conversion. Palette indices, fill flags, font handles, and other control
values remain integer-only. This is pixel rounding, not subpixel rendering.
`PALETTE start,rgb[,rgb...]` changes a contiguous range in the display-wide
palette. Each `rgb` is a packed 24-bit `RRGGBB` integer (red in bits 16–23,
green in bits 8–15, blue in bits 0–7). The range must fit within
`GPALETTESIZE()`. The retained indexed pixels are unchanged, so every window
using an edited index changes color. The command follows the range-redefinition
model of SuperBASIC `PALETTE_QL`, but this spelling and packed value contract
are QL/32-specific. Palette changes follow the current `GUPDATE` and frame-skip
settings; with updates off, a later bare `GUPDATE` presents the new mapping.
`RGB(red,green,blue)` packs three integer components in the range 0..255 into
that 24-bit value. `PALROT start,count,steps` circularly rotates the selected
range toward higher palette indices for positive steps; negative steps rotate
the other way. `PALSHIFT start,count,direction,rgb` shifts the range one entry
in direction `1` or `-1` and writes the supplied packed RGB value into the
vacated entry. `PALFADE start,count,targetRgb,amount` moves each selected RGB
component linearly toward the target by a fraction from 0 to 1, rounded to the
nearest integer. These commands operate on the shared display palette and do
not use a timer; programs control animation timing and step size. They follow
the current `GUPDATE` and frame-skip settings and are QL/32-specific.
`SYSINFO$(selector)` returns stable strings from the selected runtime profile.
Selectors `KSysVersion`, `KSysBuild`, `KSysPlatform`, `KSysDisplay`,
`KSysInput`, `KSysStorage`, and `KSysFeatures` are defined in `ql32.inc`.
`CAPABILITY(query$)` returns `KCapabilityYes` (1), `KCapabilityNo` (0), or
`KCapabilityUnknown` (-1). Capability names are case-insensitive and repeated
whitespace is collapsed. These calls describe support compiled into the
selected profile; they do not report changing state such as whether storage is
mounted or Wi-Fi is associated. `audio` and `sdc` report compiled-in music and
removable-card (`SDC:`) support, not whether a card is inserted.
`CAPABILITY("display.backlight")` is 1 where the backlight is dimmable (CYD and Tenstar,
LEDC PWM 5 kHz 8-bit) and 0 elsewhere. `BRIGHTNESS n` (integer 0..255, 255 = full, the boot
default; nothing is persisted) sets it and `BRIGHTNESS()` returns the level, or -1 when the
backlight is fixed. On such boards the statement fails with a trappable "display backlight
is not adjustable" error. `BRIGHTNESS` is a function only when followed by `(`, so it can
still be used as a variable name.

### Display and console defaults (`DEFAULTS`)

QL/32-specific (not SMSQ/E). `DEFAULTS` restores display and console channels to a
known state, from user defaults held in a small text file or from the built-in factory
values:

| Form | Scope | Privilege |
|---|---|---|
| `DEFAULTS` | the calling session's open windows: ink, paper, OVER (normal) and fonts (built-in) | any task |
| `DEFAULTS FACTORY` | as above, always factory values | any task |
| `DEFAULTS WINDOW` / `DEFAULTS FACTORY WINDOW` | the geometry (position and size) of the calling session's open windows, restored to the default for the current display mode; ink, paper, OVER and fonts are left alone | any task |
| `DEFAULTS ALL` / `DEFAULTS FACTORY ALL` | the windows of every session, plus the display-wide palette (16 entries) and brightness | supervisor |
| `DEFAULTS SAVE [path]` | writes ink, paper (of the output channel), palette and brightness | supervisor |
| `DEFAULTS LOAD [path]` | applies a file as `ALL`; a missing file is a trappable "not found" error; rejected lines are skipped and reported afterwards | supervisor |

User defaults are the first existing of `FFS:ql32.cfg` and `SDC:ql32.cfg` (a path
override is only possible with `SAVE` and `LOAD`), at most 2048 bytes. Nothing is cached in
RAM; each use reads the file. The format is text, one `KEY value` per line, `'` or `;`
starts a comment, keys are case-insensitive:

```
INK 7            ' colour index 0..15
PAPER 0          ' colour index 0..15, must differ from INK
BRIGHTNESS 255   ' 0..255, ignored on boards without a dimmable backlight
PALETTE 1 0000FF ' index 0..15, RRGGBB hex (a leading # is allowed)
```

Entries that are not named keep their factory values. Unknown keys and out-of-range
values reject only their own line. An oversize file, or `INK` equal to `PAPER`, falls back
to factory values for the affected part. A bad file therefore cannot make the display
unusable, and `DEFAULTS FACTORY ALL` (also typed on the serial console) always recovers.
Fonts are runtime-loaded handles, so the file cannot name them; defaults reset to the
built-in font. QL/32 windows have no border attribute, so there is no `BORDER` key.
Window geometry, display mode and rotation are not part of the defaults file or of plain
`DEFAULTS`; `DEFAULTS WINDOW` (QL/32-specific) restores geometry separately. It resizes
and repositions every open window of the calling session to the default bounds the
platform registered for that channel in the current display mode (on a board with a
default console strip, `#0` returns to that strip; `#1` and other windows without a
registered default return to the session viewport). `FACTORY` is accepted and equivalent,
since no file is involved. It cannot be combined with `ALL`, `SAVE` or `LOAD`
(`DEFAULTS ALL WINDOW` is a usage error); windows of other sessions are never touched.
Contents are kept where they fit, as with `WINDOW`. The defaults follow display-mode
changes, so they may differ per board and mode. If a window must grow and canvas memory
is refused, the statement fails with a trappable out-of-memory error before any window is
changed; an allocation failure part-way leaves earlier windows restored and raises the
same error. On adapters without window geometry it fails with a trappable "not adjustable"
error. Resetting the
`#0` colours clears the console. On CYD and Tenstar, a `ql32.cfg` on `FFS:` is applied at
boot as `DEFAULTS ALL`, placed in front of `startup.bas` (so it is line 1 of the startup
program), after the built-in factory values. Defaults are never applied implicitly by
`RUN`, `NEW` or task exit. `DEFAULTS` is a reserved word.

Numeric profile properties are read through the same function: `CAPABILITY("display.width")`,
`CAPABILITY("display.height")` (physical pixels, independent of the current window) and
`CAPABILITY("display.depth")` (bits per pixel: 16 on CYD and Tenstar, 3 on the VGA boards,
8 on the host) return the number, or -1 when the profile does not define it. Current profiles include the host, Olimex VGA,
CYD, and Tenstar ESP32-S3 targets.

`TILE` is a supervisor-only display command that re-arranges all visible
retained windows to fit the screen. It is provided by graphics services that
support multi-window composition; the command reports unsupported service
errors on other adapters.
`LINE x,y` sets the current graphics cursor without drawing;
`LINE TO x,y` draws from that cursor and advances it; `LINE x,y TO x2,y2`
draws from the supplied start point and advances it to the endpoint. The
existing `LINE x1,y1,x2,y2` form remains available and also advances the
cursor. `GX()` and `GY()` return the cursor coordinates. Cursor state belongs
to each session and graphics channel. These forms implement the basic
cursor-relative subset of SuperBASIC `LINE`; omitted polyline-list forms are
not claimed compatible.
graphics commands use the current graphics output default; channel-qualified
graphics commands use a `#channel` selector. The clear command accepts
`CLS`, `CLS #channel`, `CLS ink,paper`, or `CLS #channel,ink,paper`; the color
form leaves those colors active for subsequent drawing. `CLOSEWINDOW` accepts
an optional `#channel` selector. Unqualified text output uses the current
output default. `CHANNEL #channel` changes the logical
default for all unqualified output operations, including text and graphics.
`CHANNEL #source TO
#destination` directly rebinds the source handle to the endpoint currently
bound to the destination. The binding is shared, session-local, and applies to
all operations; the source retains its original endpoint, restored by
`CHANNEL #source TO #source`. If the default is still `#1`, rebinding `#1` to
`#2` makes unqualified output and explicit `#1` operations use `#2`'s endpoint.
Graphics fail if that endpoint lacks graphics capability. Changing the default
to `#0` selects `#0` for unqualified output; explicit selectors still use the
selected handle's active binding. The current runtime still resolves per-session
routes per operation; direct binding is the approved target architecture.
`MIRROR #source TO #destination` (QL/32-specific; no SMSQ/E reference)
adds a session-local text mirror: every text write to the source's resolved
endpoint (PRINT, WRITE, LIST, DIR, CAT, HELP, diagnostics and prompts) is also
written to the destination, which may be `#0`, `#1`, a window, serial, file or
null channel. From the moment the mirror is set up, graphics drawing and state
commands to a screen or window source (PLOT, LINE, RECT, CIRCLE, TEXT, BLIT, GCOPY, CLS,
AT, INK, PAPER, OVER, FONT, GFONT) are also executed as-is on each window or
screen destination, which keeps its own size, position and palette; nothing is
scaled or copied, out-of-window pixels are clipped, and a destination error
disables the mirror. WINDOW, CLOSEWINDOW and palette commands are never
forwarded. INPUT echo is not mirrored; reads are never mirrored. Self-mirroring, chains and cycles are
rejected, a source has at most 4 mirrors, and tasks do not inherit mirrors.
Mirror writes never block or fail the program: a failing destination is
disabled, and a full serial buffer drops bytes (platform serial writer is
non-blocking) and counts them. A paged listing is mirrored once in full.
`MIRROR DELETE #destination` removes all mirrors into it, `MIRROR LIST` shows
relations, drop counts and failures, and closing a channel removes its
relations.
Channel handles belong to one interpreter session. A task launched by the
embedded `TASK` command has its own `#0`, `#1`, and opened handle numbers; a
number in one session does not select a handle in another. The sessions still
use shared platform services and physical devices, such as the same display,
SD card, and serial console. Worker text is routed to the supervisor's output
stream. `GETCHANNEL(KChannelCount)` returns the open-channel count;
`GETCHANNEL(KChannelHandle, position)` returns the handle at the zero-based
position in ascending-handle order; and `GETCHANNEL(KChannelType, #handle)`
returns the endpoint type. These selector constants are provided by
`ql32.inc`. `OPEN(KDeviceFile, path, mode)`, `OPEN(KDeviceSerial)`, and
`OPEN(KDeviceNull)` open file, serial-output, and null-output endpoints;
the legacy `OPEN(path, mode)` file form remains supported. The null endpoint
discards text, byte, and graphics output. Serial and null input are not
implemented. `OPEN(KDeviceWindow)` allocates a graphics window channel with no
arguments; use `WINDOW #channel,x,y,w,h` to position and size it.
`OPEN(KDeviceTouch)` opens a touch event channel on a capable display profile.
`INPUT #touch, type%, x%, y%, window%` reads the next event record and suspends
only the current session while it waits. Coordinates are local to the hit
window; `window%` is its BASIC channel handle. Event constants are `KTouchDown`, `KTouchMove`, `KTouchUp`, and
`KTouchCancel`. Reserved channels `#0` and `#1` are still managed outside the
opened-endpoint registry.

For text output, `WRITE channel, text$` is a one-string, newline-terminated
write. `PRINT #channel` supports multiple expressions and separators. A
trailing backslash emits an explicit line feed; a trailing semicolon suppresses
`PRINT`'s automatic final line feed. For example:

```basic
file = OPEN("messages.txt", "WRITE")
WRITE file, "Written with WRITE"
PRINT #file, "Written with PRINT"\
CLOSE file
```

Both lines are written to `messages.txt`, each followed by a line feed.

The interpreter supports channel-qualified `PRINT`, `LIST`, `DIR`, and
`WRITE`: text output can go to the retained window for `#1`, the console stream
through `#0`, or an open file, serial, or null channel. These operations follow
the default and route rules above. Graphics commands also accept a channel
selector and follow those rules; drawings target the graphics window `#1`,
while null-target drawings are discarded. `READ$` and `EOF` work with open file
channels. Line-oriented
BASIC `INPUT` defaults to keyboard channel `#0`; file channels can be selected
explicitly. A prompt defaults to output channel `#1` and may select an
independent prompt channel. Supported forms are:

```basic
INPUT variable
INPUT promptExpression; variable
INPUT #readChannel, variable
INPUT promptExpression #readChannel, variable
INPUT #promptChannel, promptExpression, #readChannel, variable
INPUT #1, "Serial line?", #3, response$
```

`GUPDATE 0` suppresses automatic presentation while drawing commands still
modify their retained canvases. This also defers system-layer redraws, so they
cannot expose pending canvas changes through a full-frame fallback. Bare
`GUPDATE` forces the current composed screen to display without changing the
selected mode. `GUPDATE 1` restores automatic presentation. `ql32.inc` defines
`KGupdateOff = 0`, and both
`KGupdateOn` and `KGupdateAuto` as `1`; they name the automatic mode, which is
immediate on current presenters. Other numeric modes are reserved. Update
suppression controls the shared physical display, so it affects drawing from
all sessions until a later `GUPDATE 1`. Use it around a drawing batch, then
call bare `GUPDATE` once to present the batch.

`GUPDATE SKIP,n` configures presentation skipping without changing the
automatic/off mode. After a frame is presented, the next `n` automatic or
explicit presentation requests are skipped; `n=0` presents every request.
Drawing still updates retained canvases during skipped requests, and the next
presented frame includes those changes. The skip count is shared by all
sessions because they share one display. Bare `GUPDATE` requests are subject
to the active skip count.

When a BASIC program returns control to its console, or reaches an interactive
UI request such as a dialog, menu, pager prompt, or keyboard `INPUT`, QL/32
restores automatic updates, clears the frame-skip count, and presents the
current composed screen. This graphics state remains active after the UI
request completes until BASIC changes it again.

Prompt expressions must evaluate to strings. Keyboard input
suspends only its BASIC session and resumes when the UI presenter submits a
line. File-channel `INPUT` reads one line synchronously and raises an error at
EOF. Configured serial hardware channels support asynchronous line reads as
specified in [QL32-HW-001](QL32-HW-001.md); the legacy zero-argument serial
output endpoint and null channels do not support input.

Random access uses `#channel AT offset` (QL/32-specific; no SMSQ/E
compatibility is claimed). `offset` is a zero-based absolute byte position,
a nonnegative integer from 0 through the file length. `FPOS(channel)` returns
the current byte position and `FLEN(channel)` returns the file length. Relative
and from-end positioning use arithmetic: `#c AT FPOS(c) + 10`,
`#c AT FLEN(c) - 4`. Seeking exactly to the length leaves the channel at EOF;
`AT` clears EOF state. An offset beyond the length raises error 5 (no
clamping); a non-integer or negative offset raises error 5 and a non-numeric
operand raises error 4. A closed or invalid handle raises error 14. Append
channels and non-file channels cannot seek or report position (append channels
raise error 14, other endpoints error 13). `FPOS`/`FLEN` on a closed handle
raise error 14.

`OPEN(path, "UPDATE")` opens an existing file for reading and writing without
truncation (error 10 if missing; it never creates a file). It starts at
position 0 and shares one position for reads and writes. A write may overwrite
existing bytes or extend the file at its end; because `AT` cannot move past the
length, the file never has a gap. `READ`, `WRITE`, and `APPEND` are unchanged.

Exact binary transfers use channel-context forms:

```basic
#channel IN byteCount, buffer$
#channel OUT byteCount, buffer$
```

`IN` reads exactly the requested count from the current position; `OUT` writes
that many bytes from the start of the string buffer. Counts are limited to
8192 bytes per operation. Linux directory and ESP32 SD file adapters support
these operations. Strings preserve NUL and arbitrary byte sequences for binary
I/O, but text operations such as slicing and printing assume UTF-8. Seeking
within a channel is specified above (`#channel AT offset`).

The compiler pipeline is UTF-8 source → tokens → syntax tree → semantic checks → bytecode → verifier → VM. A VM state contains variables, stacks, source location, default output channel, and error state for one session. No mutable BASIC program state belongs in process-wide globals. Errors have stable code, category, message, and source span. A failed session does not reset the host or another session. Instruction slices and cancellation checkpoints prepare for multitasking.

## 8.1 Hardware channels and binary memory operations

QL/32 hardware access uses session-owned channel handles. Programs open a
device with `OPEN`, use common channel operations, and release the endpoint with
`CLOSE`. The portable runtime validates handles and buffer ownership; platform
C++ adapters initialize the selected hardware and perform the device operations.
This API is QL/32-specific. The current Linux/macOS virtual adapter and ESP32
Arduino profiles implement GPIO, ADC, SPI, I2C, serial, parallel GPIO,
capacitive touch, and timers. IrDA is reserved but unavailable. See
[QL32-HW-001](QL32-HW-001.md) for the complete parameter contract and examples.

The scalar operations are `IN(channel)` and `IN(channel, register)`, plus
`OUT channel, value` and `OUT channel, register, value`. Binary transfer uses
managed buffers and these signatures:

```basic
buffer = ALLOC(byteCount)
POKE buffer, byte1, byte2, byte3
value = PEEK(buffer)
word = PEEK_W(buffer)
long = PEEK_L(buffer)
POKE_W buffer, word
POKE_L buffer, long
count = IOREAD(channel, register, buffer)
status = IOWRITE(channel, register, buffer)
XFER #channel, txAddress, txLength, rxAddress, rxLength
DEALLOC buffer
```

`PEEK`/`POKE` operate on bytes; `_W` and `_L` operations use native target
byte order. The byte-list form of `POKE` writes bytes in source order. Device
transfers never byte-swap. `ALLOC` buffers belong to the current session, are
bounds-checked, and are released explicitly with `DEALLOC` or automatically
when the session ends. `IOREAD` returns the number of bytes read or a negative
error code; `IOWRITE` returns zero on success or a negative error code.
`XFER` is the raw SPI operation with separate transmit and receive buffers.
No `IN$` function is defined. `READ$` remains the line-reading form for
configured serial channels and waits asynchronously for a complete line.

The device-kind constants and common selectors are declared in `ql32.inc`;
board-specific pin and bus assignments are supplied by board include files.
Hardware initialization, pin reservation, bus ownership, and rollback on failed
open are responsibilities of the platform adapters. Scalar `IN` and `OUT` do
not repeat initialization.

## 9. UI boundary and deferrals

Native commands and procedures are statement forms: write the name followed
by zero or more comma-separated arguments, without call parentheses (for
example, `ROTATE 90`, `ALERT title$, message$`, or `draw_line x1,y1`).
Functions return values and require parentheses around their arguments,
including empty parentheses for zero-argument functions (for example,
`GWIDTH()` or `CONFIRM(title$, message$)`). A function call must be used in an
expression; a procedure cannot be used as an expression. A side-effecting
operation may deliberately provide both forms when it is useful as a command
and as a value-returning function. The command form performs the operation and
reports its result through normal command output; the function form returns
the result and does not print implicitly. Both forms must use the same runtime
operation. `TASK` is the first example: `TASK "worker.bas"` starts a task
and reports its ID, while `worker_id = TASK("worker.bas")` returns the ID for
later use. Parentheses remain part of other syntax such as definition
parameter lists, array indexing, string slicing, and grouping. These rules
apply to built-ins and user-defined procedures/functions alike.
`IPRINT [INK color,] [PAPER color,] [FLASH mode,] text$[, durationSeconds[, position]]`
posts a non-blocking graphical information toast. Duration must be positive
and defaults to three seconds. Position defaults to bottom-left and may be set
to one of the four `KDlgPos...` corner flags from `ql32.inc`. Ink and paper
default to palette indices 0 and 7. `FLASH` defaults to `KInfoFlashOff`; modes
are `KInfoFlashOff` (steady), `KInfoFlashText` (text color alternates between
ink and paper), and `KInfoFlashPaperInk` (ink and paper swap). The toast has no
title or buttons and disappears automatically. `IPRINT` is QL/32-specific.
`BUSY [INK color,] [PAPER color,] [FLASH mode,] text$[, position]` schedules a
no-title, no-button busy toast after three seconds; it persists until
`BUSY OFF`. It uses the same color, mode, and corner defaults as `IPRINT`.
Program completion and runtime errors clear it automatically. This is
QL/32-specific behavior inspired by OPL's delayed `BUSY` message.
OPL-inspired `ALERT` and `CONFIRM`
are M2 native APIs, drawing is M3, and declarative `DINIT`, `DEDIT`, `DINT`,
`DIALOG`, `MINIT`, `MCARD`, and `MENU` are M4 APIs. SuperBASIC remains the core
language, including its loop forms; selected OPL-inspired refinements may be
added when they simplify QL/32 without replacing that core. See
[QL32-UI-001](QL32-UI-001.md). These are class P, not OPL source-compatible.
`ALERT`, `CONFIRM` and the declarative dialogs suspend only the calling session and
need a user to answer them; there is no automatic-answer hook, so unattended programs
should use the non-blocking `IPRINT` and `BUSY` instead.

Full historical numeric formats, `GO SUB` compatibility, third-party toolkit commands, historical channel syntax, `WHEN ERRor`, `TRY/CATCH`, `IMPORT`, native plugins, and unrestricted hardware access are outside the first M1 slice.

## 10. M1 conformance and unresolved choices

| Slice | Executable evidence |
| --- | --- |
| 1 | Linux build and CLI; lexer/parser for assignments and expressions; source-span diagnostics |
| 2 | Verified bytecode VM; isolated session state; variables and `PRINT`; `hello.bas` runs |
| 3 | Block `IF`, block and inline `FOR` with mixed ranges, `NEXT`/`EXIT`, `REPeat`; loop and branch edge cases |
| 4 | Procedures, functions, locals, verified recursion limit, arrays, block `SELect ON` |
| 5 | In-memory numbered lines; persistent terminal REPL; `LIST`, `RUN`, `NEW`, immediate statements; shared Linux conformance suite |

The 33-case suite covers success cases, syntax/type failures, overflow,
division by zero, array bounds/allocation limits and parameter type/rank,
stored-program validation, array references, source-order range evaluation,
session isolation, REPL recovery, recursion limits, and cancellation. Expression and output
cases shall include `-2^2` → `4`, `2^3^2` → `64`, `NOT 2 = 0` → `1`,
`-7 DIV 3` → `-3`, and `-7 MOD 3` → `2`, plus mixed-type rejection and each
`PRINT` separator. Class S requires a source link and tests of syntax and
behavior.

The expression precedence/conversion rules, Boolean truth model, `PRINT`
separators/formatting, and line-number replacement behavior are specified
above. M1 acceptance is complete: the supported-keyword and semantic cases
pass on a clean Linux build, the compiler and VM are separate portable layers,
and emitted bytecode is structurally and stack-flow verified before execution.
Forward calls and incomplete blocks are intentionally accepted during line
entry; unresolved calls are checked when the complete stored program is
compiled by `RUN`. Multiple-range evaluation is tested once in source order.
Nested inline loops are outside the explicit M1 grammar, and board allocation
limits are a later hardware qualification item. Broader SMSQ/E compatibility
claims remain limited to behavior with both source references and tests.

## 11. Built-in reference index (2026-11-22 audit)

This section lists every built-in command, function, shell command, and
debugger command that the 2026-11-22 implementation accepts. It is derived from
the keyword and built-in tables in `src/language/interpreter.cpp`, not from
other documents. Detailed semantics stay in the sections named in the last
column. Everything here is QL/32-specific unless a row cites a reference; no
SMSQ/E compatibility is claimed without a cited source and a conformance test.
Arities come from the compiler's built-in signature table.

### 11.1 MUSIC, BEEP, VOLUME (audio)

Audio is implemented on the Olimex ESP32-SBC audio adapter (GPIO25 DAC,
`MusicService` in `src/platform/olimex_vga`) and, experimentally, on the CYD
(same service on the GPIO26 DAC2 speaker output). Targets without PSRAM
(the CYD) do not decode VTX files into RAM: the first `MUSIC PLAY` transcodes
the file into a QL/32-specific plane cache (`.q32v-<hash>`, version 2, LZ-compressed in
256-frame windows, typically 12-38% of the raw 14 or 16 bytes per frame) on `SDC:/`, or on `FFS:/` when no SD card is present or it is
write-protected, and later plays reuse it. Playback then needs about 8 KiB of
heap for any song length. YM2!/YM3!/YM3b/YM5!/YM6! files (raw or LHA wrapped,
up to 256 KiB packed) take the same path with a `Q32Y` cache (14 or 16 register
bytes per frame compressed the same way, any YM5/YM6 register layout); measured on the CYD a playing YM
costs about 15 KiB of heap, all released by `MUSIC STOP` apart from the music
service's retained task stacks. Digi-drum samples stay in RAM (at most 12288
samples in total; further drums are silent) and title/author/comment are not kept.
The first play of a song needs seconds to a few minutes to write the cache. Linux, Tenstar, and LILYGO
raise "music service unavailable" / "audio service unavailable". One session at
a time owns the output; another session's request raises `ResourceBusy`.

On PSRAM-equipped audio targets, `MUSIC PLAY` also accepts four-channel
`M.K.` MOD files up to 512 KiB. It reads the file in bounded steps into PSRAM,
yielding between steps. Playback uses the same session ownership, volume,
pause, resume, stop, and readback as the existing formats. The initial decoder
supports a subset of ProTracker effects. Modules finish at the end of the order
list unless pattern commands direct playback elsewhere; a backward position
jump repeats indefinitely. A sample that declares more data than the file
contains, or a loop beyond the sample, is clamped. The module header
supplies `MUSIC TITLE$()`, and `MUSIC LEN()` returns zero.

MOD effects supported (QL/32-specific subset, adapted from PatiSonic, MIT; see
`THIRD_PARTY_NOTICES.md`): arpeggio `0xy`, slide up/down `1xx`/`2xx`, tone portamento
`3xx`, vibrato `4xy`, volume slides `5xy`/`6xy`/`Axy`, sample offset `9xx`, position
jump `Bxx`, set volume `Cxx`, pattern break `Dxx`, speed/tempo `Fxx`, and extended
`E1x`/`E2x` fine slides, `E6x` pattern loop, `E9x` retrigger, `EAx`/`EBx` fine volume,
`ECx` note cut, `EDx` note delay, `EEx` pattern delay. No SMSQ/E or ProTracker
conformance claim is made; tick timing follows the PAL ProTracker model (50 Hz at
tempo 125). Vibrato/tremolo waveform selection, `E3x`-`E5x`, `E7x`, `E8x`, `EFx`,
and `7xy` are ignored.

**STC (compiled Sound Tracker v1.x, QL/32-specific).** One AY chip, three voices,
50 Hz tick, 1.7734 MHz clock, up to 65535 bytes. The format has no signature, so
`MUSIC PLAY` recognises it from a consistent header (tempo byte, position, ornament
and pattern table offsets with 99-byte samples and 33-byte ornaments); STC is tried
before SQT. The format and renderer follow the ZXTune description cited in
`THIRD_PARTY_NOTICES.md` via PatiSonic. Playback ends at the end of the position
list (no loop). **No real STC file has been played yet**: the decoder is host-tested
only with a synthetic module.

| Statement | Effect |
| --- | --- |
| `MUSIC PLAY path$` | Plays a tracker/chip file; the decoder is chosen from file content: VTX, YM2!/YM3!/YM3b/YM5!/YM6! (raw or LHA `-lh5-`/`-lh0-`), PT3, SQT, and four-channel `M.K.` MOD on audio targets with PSRAM (see section 8). Loops where the format has a loop point. |
| `MUSIC WAV path$` | Streams an uncompressed PCM WAV (8-bit unsigned or 16-bit signed, mono/stereo, 4000-48000 Hz, resampled to 22050 Hz) from storage with a 2 KiB buffer. Other formats raise a runtime error. QL/32-specific, not SMSQ/E. |
| `MUSIC TEST` | Starts a 1 kHz sine test tone until `MUSIC STOP`. |
| `MUSIC STOP` | Stops all audio from the owning session and releases ownership. |
| `MUSIC PAUSE` / `MUSIC RESUME` | Pauses/resumes the owner's music. |
| `MUSIC STATUS` | Prints `MUSIC PLAYING`, `MUSIC PAUSED`, or `MUSIC STOPPED`. |
| `BEEP duration, pitch [, waveform]` | See section 8 (`1..600000` ms, `20..10000` Hz; waveforms 0..4 or names). |
| `VOLUME level` | Global output level `0..255`, default `128`, not persistent. |

`MUSIC` takes exactly one subcommand; `PLAY` and `WAV` require a string path,
the others take no argument. Example:

```basic
MUSIC WAV "FFS:/jingle.wav"
PAUSE 2000
MUSIC STATUS
MUSIC STOP
```

`MUSIC` is also in the shell command list. Not supported: YMT2/MIX and PT3
TurboSound; no other formats are recognised.

### 11.2 Statements and keywords

`PRINT`, `AT` (also `#ch AT offset`), `DATA`, `READ`, `RESTORE`, `STOP`, `DIM`,
`SELect ON`, `ON`, `REMark`, `GO TO`/`GOTO`, `REMAINDER`, `IF`/`THEN`/`ELSE`/
`END IF`, `FOR`/`TO`/`STEP`/`NEXT`, `REPeat`/`EXIT`, `DEFine PROCedure`/
`FuNction`, `LOCal`, `RETurn`, `CONST`, `OPTION`, and the operators `DIV`,
`MOD`, `AND`, `OR`, `XOR`, `NOT`. Sections 2-7.

`DIM name(d1[,d2...])` accepts non-negative integer upper bounds up to
2147483647 per dimension but the **total element count is capped at 1,000,000
per array on every target** (`array allocation limit exceeded`). On ESP32 the
request must also fit the largest free heap block (`array exceeds available
memory`); the preflight uses 8 bytes per numeric element (numeric arrays are
stored as raw doubles since 2026-11-22) and `sizeof(std::string)` per string
element. Dimensioned arrays are session-owned and passed by reference.

### 11.3 Channel, file and memory commands

| Syntax | Notes |
| --- | --- |
| `OPEN(path$, mode$)` | Function; modes `READ`, `WRITE`, `APPEND`, `UPDATE`. Section 8. |
| `CLOSE h`, `WRITE #c, ...`, `INPUT [#c,] ...`, `READ$(c)`, `EOF(c)` | Section 8. |
| `#c AT offset` | **SEEK equivalent**; there is no `SEEK` keyword. Zero-based absolute byte offset `0..FLEN`. QL/32-specific. |
| `FPOS(c)`, `FLEN(c)` | Current position and length. |
| `#c IN n, buf$`, `#c OUT n, buf$` | Exact binary transfers, at most 8192 bytes. |
| `CHANNEL #c [TO #d]`, `GETCHANNEL(selector)` | Default-channel routing and lookup. |
| `IN(port)`, `OUT port, value`, `IOREAD(pin)`, `IOWRITE(pin, value)` | Hardware channels, section 8.1. |
| `ALLOC(n)`, `DEALLOC h`, `PEEK`/`PEEK_W`/`PEEK_L(h, offset)`, `POKE`/`POKE_W`/`POKE_L h, offset, value`, `XFER` | Session-owned binary buffers, section 8.1. |

### 11.4 Functions

String: `LEN`, `LEFT$`, `RIGHT$`, `MID$`, `REPT$`, `CODE`, `ASC`, `CHR$`,
`UPPER$`, `LOWER$`, `STR$`, `VAL`, `HEX$`, `BIN$`, `EVAL`, `EVAL$`, `LOC`.
Numeric: `SIN`, `COS`, `SQRT`, `LN`, `EXP`, `ATAN`, `INT`, `ABS`, `SGN`, `RND`, `RGB`, `CPUFREQ`, `FREE`, and the 32-bit
bit functions `BAND`, `BOR`, `BXOR`, `BNOT`, `ROL`, `ROR`, `SRA`, `SRL`, `SLA`,
`SLL`. `RANDOMIZE seed` seeds `RND`. Errors: `ERR`, `ERR$(code)`, `ERRX$`.
Tasks: `TASK`, `TASKRESULT`, `GETTASK`. System: `SYSINFO$(selector)`,
`CAPABILITY(selector)`, `MODE(selector)`.

### 11.5 Graphics, windows, fonts, images, palette

| Syntax | Notes |
| --- | --- |
| `INK c`, `PAPER c`, `OVER m`, `FLASH ...`, `RGB(r,g,b)` | Colour state; `RGB` returns a packed colour. |
| `PLOT x,y`, `LINE x1,y1,x2,y2`, `RECT x,y,w,h`, `CIRCLE x,y,r`, `TEXT x,y,text$` | Drawing into the selected window. |
| `CLS`, `ROTATE deg`, `TILE`, `GUPDATE`, `BLIT ...`, `GCOPY ...` | Section 9 / API M3. `GUPDATE` batches present. |
| `WINDOW x,y,w,h`, `CLOSEWINDOW` | Section 9 / API M3-M4. |
| `PALETTE i,rgb`, `PALROT`, `PALSHIFT`, `PALFADE`, `GPALETTE$(i)`, `GPALETTESIZE()` | Indexed palette; 16 entries on retro/PSRAM-DMA profiles. |
| `FONT`, `GFONT`, `LOADFONT(path$)`, `GETFONT(...)`, `UNLOADFONT` | Fonts. |
| `LOADIMAGE(path$)`, `UNLOADIMAGE h`, `BLIT` | QIMG v2 indexed images. |
| `GWIDTH()`, `GHEIGHT()`, `GDEPTH()`, `GORIGINX()`, `GORIGINY()`, `GROTATION()`, `GX()`, `GY()` | Canvas queries; `GDEPTH` returns bits per pixel. |
| `MODE modeId[,options]`, `MODE(KModeCurrent)`, `MODE(KModeOptions)` | Runtime display mode; see 11.7. |

### 11.6 UI, dialogs, menus, network

`ALERT title$, text$`, `CONFIRM(title$, text$)`, `IPRINT`, `BUSY` (section 9);
declarative dialogs `DINIT([title$, options])`, `DTEXT d,label$`,
`DEDIT d,label$,initial$`, `DINT d,label$,initial,min,max`,
`DFLOAT d,label$,initial,min,max`, `DCHOICE d,label$,initial,"A|B|C"`,
`DCHECK d,label$,state`, `DBUTTONS d,accept$,cancel$`, `DIALOG(d)`,
`DGET$(d,field)`, `DGET(d,field)`; menus `MINIT(title$)`, `MCARD m,id,label$,
shortcut$`, `MENABLE m,id,enabled`, `MENU(m)`. Syntax and presenter behaviour:
[QL32-UI-001](QL32-UI-001.md). Network: `GETNET ssid$,password$`, `DISNET`,
`NETSTAT$()`, `NETADDR$()`, `NETSIGNAL()` ([QL32-NET-001](QL32-NET-001.md)).

### 11.7 Display modes

`MODE` is runtime-selectable and supervisor-only (workers keep running).
`MODE 0/1/2` = 320x200 / 320x240 / 400x300 on `olimex_esp32_sbc_retro`
(single framebuffer, 16-entry RGB222 palette, boots in mode 2); modes 3/4
(640x400/640x480) are rejected there with "mode N is unavailable" and need the
`olimex_esp32_sbc_fabgl_psram` image. Fixed-mode builds report their single
mode. Shell form: `MODE [LIST|name|modeId[,options]]`. See
[QL32-PLAT-001](QL32-PLAT-001.md) and [QL32-API-001](QL32-API-001.md).

### 11.8 Shell and debugger commands (not compiled BASIC statements)

Shell: `HELP`, `RUN`, `LIST [a [TO [b]]]`, `LIST [#ch,] PROC|FN [name]`, `LIST GLOBALS|LOCALS`, `EDIT [n]`, `RENUMBER [start,step]`,
`DIR`, `CAT`, `PAGER`, `NEW`, `LOAD`, `SAVE`, `DELETE`, `RENAME`, `FORMAT`, `CD`,
`REBOOT`, `TASKS`, `TASKCHANNELS`, `KILL`, `TASKVIEW`, `WINDOWMODE
[ISOLATED|SHARED]`, `MODE`, `TASKRESULT`, `LOGON`, `LOGOFF`, `SUSPEND`,
`RESUME`, `SLICE`, `PRIORITY`, `MUSIC`. Monitor-only: `RECV`, `SEND`, `SCREEN`
(YMODEM/BMP capture, see README).

Debugger: `DEBUG id`, `BREAK line`, `CLEARBREAK line`, `BREAKPOINTS`, `STEP`,
`NEXT`, `CONTINUE`, `DEBUG CONTINUE`, `WHERE`, `LOCALS`, `GLOBALS`, `STACK`,
`STATS`, `WATCH expr`, `UNWATCH expr`, `WATCHES`, `EVAL expr`, `DIAGNOSTICS
ON|RESET`, `TRACE ON`, `DEBUGBAR`. Breakpoint lines are BASIC line
numbers (`1..32767`) in numbered programs and physical source lines in
unnumbered programs. `EVAL` and watches accept side-effect-free expressions only.
Details: README "Debugger".

### 11.9 Compiled program representation

Programs compile to a compacted bytecode (2026-11-22): one `Instruction` record
is 40 bytes on x86-64 (was 256), with interned text pointers, packed flag bits,
narrow 16-bit line/column fields and one shared operand word; rarely used
metadata is kept out of line. A program that exceeds a narrow field (for
example more than 65535 source lines/columns or 65535 call arguments) fails to
compile with "program exceeds a bytecode field limit". Behaviour is unchanged;
see [QL32-VM-001](QL32-VM-001.md) and the
[bytecode memory report](../test-results/bytecode-memory-2026-11-22.md).
