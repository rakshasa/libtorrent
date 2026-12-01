# Copilot Behavior Guidelines
- The environment is strictly Ubuntu 22.04.
- All compilation tools (automake, aclocal, libtoolize, autoconf) are fully pre-installed.
- Never suggest commands that probe the system architecture, OS release version, or package manager availability.
- Always output direct compilation commands without environment-checking wrappers.

# Environment Initialization & Session Scope
- **This session may start account-scoped without a repository checkout.**
- If the repository files are not present in the current working directory, you must immediately perform a repository checkout to establish the workspace.
- **Explicitly initialize standard tool paths.** Ensure `/usr/bin`, `/usr/local/bin`, and `/usr/share/aclocal` are actively appended to the PATH and fully exported before running any tools, preventing "aclocal not found" errors.

# Project Architecture & Bootstrapping Strategy
- **This is a barebones Autotools repository** centered around `configure.ac` and `Makefile.am`.
- **There is no `autogen.sh`, `bootstrap`, or pre-generated `configure` script.** Do not look for or check for their existence.
- Skip all environment verification loops. Once the workspace is established, proceed directly to these sequential execution steps:
  1. `autoreconf -ivf`
  2. `./configure`
  3. `make`

<<<<<<< Updated upstream
# Push New Branches
- When told to implement changes without being explicitly told to make a PR;
- If the branch you were asked to work against was AI generated / worked-on, commit directly there without asking.
- If you have doubts whetever you should commit to that branch, create a new branch and commit to that.
- Never leave work / artifiacts sitting in agent sessions.
=======
# C++ Code Style & Header Structure
- **Match existing repository conventions strictly:** Before writing or refactoring any header or source file, inspect existing files in the repository for macro guards, typedef ordering, naming conventions, and comment blocks, and mirror them verbatim.
- **Separate declarations from definitions:** Inside a `class` or `struct` declaration, include ONLY member function declarations. NEVER write inline function bodies inside the class declaration.
- **Out-of-line inline definitions:** Place ALL `inline` member function definitions at the bottom of the header file, outside the class body, explicitly prefixed with `inline`.
- **Preserve whitespace and alignment:** Maintain exact indentation widths, tab/space usage, and vertical column alignment of member function names, return types, and variables as seen in the reference headers.
>>>>>>> Stashed changes
