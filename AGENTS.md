# AGENTS.md

Rules for any agent writing code in this repo. Read all of it before
touching a file. Sources: the suckless philosophy and style guide, OpenBSD
style(9), Rob Pike's "Notes on Programming in C", and the Linux kernel
coding style. Where they disagree, this file picks one and says so.

## Philosophy

Simplicity, clarity, frugality. The software here is for experienced users
and is meant to stay small enough to read in one sitting.

- Fewer lines is progress. A change that deletes code beats one that adds
  it. Never measure work by lines written.
- Do not add a feature to solve a problem a config value, an existing
  patch, or a shell script already solves.
- No speculative code: no options nobody asked for, no hooks "for later",
  no abstraction with one user.
- Clever code is a bug that has not happened yet. Write the boring version.
- If a design needs a long comment to explain it, the design is wrong.
  Simplify the code instead.

## Repo layout

One directory per program, each with its own Makefile. This repo is the
source of truth for every program in it. The old standalone repos
(`~/src/dwm`, `~/src/st`, ...) are retired; never edit or build from them.
Installed binaries must come from here.

`dwm` is dwm-flexipatch. Before writing new dwm code, check `patches.h`:
most features already exist as a `*_PATCH` toggle. Turning a toggle on is
always preferred over new code. New dwm behavior that is patch-shaped goes
behind its own `*_PATCH` define, following the existing pattern
(`#if FOO_PATCH ... #endif // FOO_PATCH`). That `//` on `#endif` lines is
the flexipatch convention; keep it there and nowhere else.

### config.h

The build reads `config.h`. How it gets there differs per program:

- **dwm, st, slock:** `config.h` is generated from `config.def.h` and not
  tracked. Edit `config.def.h`. The Makefile only copies it when
  `config.h` is missing, so delete the stale `config.h` before building
  or the edit is silently ignored.
- **dmenu, dwmblocks, quark, surf, tabbed, xnap:** `config.h` is tracked.
  Edit `config.h`. If `config.def.h` was identical to it, keep them
  identical.

## Building

- Never run `make`, `make install`, or any compile unless Kris explicitly
  says "build" (or "rebuild") in his message. Builds have frozen this
  machine before. If a change needs a build to take effect, say so and
  stop.
- When building is authorized: one program at a time, from its directory
  here, with `sudo make clean install`.
- Never kill or restart a running program (dwm, dwmblocks, st, ...). Tell
  Kris it needs a restart and let him do it.

## Commits

- Commit and push each logical change. Stage only the files you touched.
- No `Co-Authored-By` lines.
- Never commit build output: binaries, `*.o`, `*.so`, generated
  `config.h`.

## C style

The most important rule is consistency with the file you are editing. Match
it even where it breaks a rule below. The rules below apply to new files and
new functions.

### Language

- C99 without extensions, POSIX.1-2008 (`_POSIX_C_SOURCE 200809L` or
  `_XOPEN_SOURCE 700`).
- All declarations at the top of the block. No declarations mixed with
  code, no `for (int i = ...)`.
- `/* */` comments only (except the flexipatch `#endif //` lines above).
- No `bool`; use `int`.
- Write `unsigned int`, never bare `unsigned`.
- `NULL` for null pointers, never `0` or `(type *)0`.
- Do not cast the return of a function returning `void *` (`malloc` etc.).
- No `register`.
- Flags set in signal handlers are `volatile sig_atomic_t`.

### File layout

In order:

1. Comment with the license and a one-line description of the file.
2. System headers, alphabetical. Then a blank line, then local headers.
   If an order is forced, say why in a comment.
3. Macros.
4. Types.
5. Function prototypes, grouped logically, with parameter names (this
   is suckless/dwm practice; OpenBSD omits them, we do not).
6. Global variables.
7. Function definitions, in the same order as the prototypes.
8. `main` last.

Headers do not include other headers (Pike). Each `.c` file includes what
it needs, in the right order. This avoids include guards and cycles.

Anything not used outside its file is `static`, functions and globals
both.

### Formatting

- Tabs for indentation, spaces for alignment. No tabs after the first
  non-tab character. Multi-line macros are aligned with spaces.
- Keep lines under 80 columns. Continuation lines get four extra spaces
  of indent.
- No trailing whitespace.
- Function definitions: return type and qualifiers on their own line,
  name at column 0 so `grep ^name(` finds it, opening brace on its own
  line:

      static void
      usage(void)
      {
      	die("usage: %s [-v]", argv0);
      }

- Every other brace opens on the same line after one space and closes on
  its own line, unless continuing (`} else {`, `} while (...)`).
- No braces around a single-line body. If one branch of an `if`/`else`
  needs braces, give both braces. If an inner statement needs braces, the
  outer one does too.
- `switch`: cases are not indented past the `switch`. Mark fallthrough
  with `/* FALLTHROUGH */`.

      switch (v) {
      case 0: /* FALLTHROUGH */
      case 1:
      	break;
      default:
      	break;
      }

- A space after `if`, `for`, `while`, `switch`, `return`. No space after
  a function name, after `(` or `[`, or before `)` or `]`. A space after
  every comma. Binary operators get spaces, unary ones do not.
- `sizeof(x)`, always with parentheses, no space.
- `*` goes with the name: `char *p`, not `char* p`.
- Parentheses only where precedence needs them or the expression is
  confusing without them.

### Names

- Short, lowercase, no embedded capitals for variables and functions
  (`maxphysaddr`, not `MaximumPhysicalAddress`). Globals with little
  context get evocative names; a loop index is `i`, a local node pointer
  is `np`.
- Be consistent: if one variable is `maxphysaddr`, its cousin is not
  `lowestaddress`.
- Procedure names say what they do. Function names say what they
  return, so they read right in an `if`: `validsize(x)`, not
  `checksize(x)`.
- Macros and enum values are uppercase. A macro that stands in for a
  function has the function's name in uppercase. Macros are
  parenthesized and avoid side effects; multi-statement macros use
  `do { ... } while (0)` with right-aligned backslashes, and the caller
  supplies the final semicolon.
- Types: typedef'd structs use CamelCase (`Client`, `Monitor`), as in
  dwm. Never `_t` suffixes (reserved by POSIX). Do not typedef builtin
  types or pointers.
- Use an `enum` for a group of related values, `#define` for standalone
  constants.

### Variables

- In a function, declare larger types first, then alphabetically; several
  per line is fine.
- Do not hide work in initializers. Never call a function in a
  declaration initializer.
- In structs, one member per line, ordered by use, then size (largest
  first), then name.

### Functions

- Short and doing one thing (kernel style). If a function needs more than
  a few levels of indentation, split it.
- Return or exit early on errors instead of nesting.
- Use `goto` to unwind cleanup at the end of a function rather than
  duplicating it or nesting.
- Functions that return -1 on error are tested with `< 0`, not `== -1`.
- Compound assignment and test is fine unless the line gets too long:

      if (!(p = malloc(sizeof(*p))))
      	die("malloc:");

- Report errors with the program's existing helper (`die()` in dwm, st,
  dmenu; `err(3)`/`warn(3)` where the program already uses them). Do not
  roll a new one.
- Think before cleaning up on fatal errors. One-shot programs may skip
  freeing memory; temp files are always removed.

### Comments

Few and brief. Comment data (globals, central structures) more than
algorithms. Use comments to introduce a section or an unusual routine, not
to narrate lines. No banners, boxes, or decoration.

    /* Single-line comments look like this. */

    /*
     * Multi-line comments look like this. Write them as real
     * sentences.
     */

### Data and algorithms

- Data dominates. Choose the right data structure and the code becomes
  obvious.
- Arrays, linked lists, hash tables, binary trees cover almost everything.
  Use simple algorithms; n is usually small, and fancy algorithms are
  slower and buggier when it is.
- Do not tune for speed without measuring. Bottlenecks are rarely where
  you expect.
- Prefer tables and function pointers (data-driven code) over chains of
  `if`. dwm's `keys[]`, `buttons[]`, and `barrules[]` are the model.
- Pointers over repeated index expressions: `np->left`, not
  `node[i].left` on every line.

### Checking

Code must compile without warnings under the program's own `CFLAGS`. Run
the build only when Kris has authorized it (see Building).

## Prose

Commit messages, READMEs, and comments: plain English, no em dashes, no
marketing words.
