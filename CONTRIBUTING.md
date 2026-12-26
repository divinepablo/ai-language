# Contributing

Anvil is young, and reports from people who try it are as useful as code.

## Report a problem

Open an [issue](https://github.com/divinepablo/ai-language/issues). Say what you did, what
happened and what you expected, and include:

- the smallest program that shows it,
- the output of `anvil version`, and your operating system.

A confusing error message is a bug too. So is anything in the documentation that is wrong or
that you had to read twice.

## Propose a change to the language

Open an issue before you write code. Describe the program you want to write and what it
looks like today. That matters more than the syntax you have in mind. Read
[the decision log](DECISIONS.md) first, as many alternatives have been weighed there. When a
proposal is accepted, the reasons go into that log as a new entry.

[Not in v1](docs/GUIDE.md#13-not-in-v1) lists what is left out on purpose.

## Change the code

1. [Build Anvil](README.md#building) and run the tests.
2. Read [ARCHITECTURE.md](ARCHITECTURE.md). Its [invariants](ARCHITECTURE.md#enforced-invariants)
   are checked by the tests.
3. Make the change, with a test. A change to the language goes into both compilers,
   `compiler/` and `self-host/`, and the tests compare them.
4. Run the whole suite, `ctest --test-dir build -j 4`.
5. Open a pull request. GitHub runs the suite on Linux, macOS and Windows.

## Change the documentation

The website is made from the Markdown in this repository, so there is one place to edit. Each
page has a link to its source at the bottom. [`www/README.md`](www/README.md) tells how to
see your changes in a browser.

**A pull request that changes what the language, the tools or the standard library do also
changes the documentation**: the page that describes it, the examples it affects, and
[CHANGELOG.md](CHANGELOG.md).

Every `anvil` code block is tested. What follows the word `anvil` says how:

| Block | What the tests do |
| --- | --- |
| starts with `module` | compile it, on its own |
| anything else | make sure it parses, as declarations or as statements |
| `file=src/a.anv` | compile it with the other files under the same heading |
| `project=name` | the same, but for all files with that name on the page |
| `should_fail=E0300` | make sure that the compiler reports exactly this error |
| `sketch` | nothing, for examples with `...` in them |

A `text output` block after a program holds what it prints. The program is run, and has to
print the same. With `args=...` it gets arguments.
